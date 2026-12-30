// The analysis cache of `lython mcp` (src/mcp/workspace) and its tools (src/mcp/tools): the
// fixture of tests/mcp/proj is the one of the `lython_mcp` ctest, the other cases build their own
// root under the temporary directory (as tests/rvm_library_test.cpp does).

#include <catch2/catch_all.hpp>

#include "diagnostics.h"
#include "json/json.h"
#include "mcp/tools.h"
#include "mcp/workspace.h"
#include "os/files.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

using namespace lython;
using namespace lython::mcp;

namespace {

// the fixture of the `lython_mcp` ctest: one clean file, one that does not parse, one importing a
// module that is not there
std::string fixture_root() {
    return (fs::path(LY_MCP_FIXTURE) / "proj").generic_string();
}

// a root of its own, under the temporary directory: `name` is removed and made again, so a run
// never reads the files of the one before
std::string scratch_root(char const* name) {
    fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir.generic_string();
}

void write_file(std::string const& path, std::string const& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

// the codes of a list of records, in order
std::vector<std::string> codes_of(Array<Diagnostic> const& diagnostics) {
    std::vector<std::string> out;
    for (Diagnostic const& diagnostic: diagnostics) {
        out.push_back(std::string(diagnostic.code.data(), diagnostic.code.size()));
    }
    return out;
}

// the text of a member of a JSON object (an absent or a non string member fails the REQUIRE)
std::string member_text(json::Value const& value, char const* key) {
    json::Value const* member = value.find(key);
    REQUIRE(member != nullptr);
    REQUIRE(member->is_string());
    return member->as_string();
}

}  // namespace

TEST_CASE("MCP_workspace") {
    outlog().disable_all();

    SECTION("a file without a diagnostic has none") {
        Workspace workspace(fixture_root());
        FileAnalysis const& analysis = workspace.file("clean.py");

        REQUIRE(analysis.ok());
        REQUIRE(analysis.parsed);
        REQUIRE(analysis.error.empty());
        REQUIRE(analysis.diagnostics.empty());
        REQUIRE(analysis.source.find("VALUE = 1") != std::string::npos);
        REQUIRE(analysis.mod != nullptr);
        REQUIRE(analysis.lex != nullptr);
        REQUIRE(analysis.sema != nullptr);
        REQUIRE(analysis.mtime_ns > 0);
        REQUIRE(analysis.size > 0);
    }

    SECTION("a file that does not parse keeps the records of the parser only") {
        Workspace workspace(fixture_root());
        FileAnalysis const& analysis = workspace.file("syntax.py");

        REQUIRE(analysis.ok());
        // sema assumes a syntactically correct AST: it does not run on a module that did not parse
        REQUIRE_FALSE(analysis.parsed);
        REQUIRE(analysis.sema == nullptr);
        REQUIRE(analysis.mod != nullptr);
        REQUIRE(codes_of(analysis.diagnostics) == std::vector<std::string>{"E-syntax"});
        REQUIRE(analysis.diagnostics[0].range.lineno == 3);
    }

    SECTION("a module that is not there is a record of sema") {
        Workspace workspace(fixture_root());
        FileAnalysis const& analysis = workspace.file("import.py");

        REQUIRE(analysis.ok());
        REQUIRE(analysis.parsed);
        REQUIRE(codes_of(analysis.diagnostics) == std::vector<std::string>{"E-import-module-not-found"});
    }

    SECTION("a file edited between two calls is analysed again") {
        std::string root = scratch_root("lython_mcp_workspace_edit");
        write_file(root + "/edit.py", "x = 1\n");

        Workspace workspace(root);
        FileAnalysis const& first = workspace.file("edit.py");
        REQUIRE(first.ok());
        REQUIRE(first.parsed);
        REQUIRE(first.diagnostics.empty());
        REQUIRE(first.source == "x = 1\n");
        int64_t mtime = first.mtime_ns;

        // the file changes on the disk: the mtime is bumped and the content replaced
        write_file(root + "/edit.py", "x = 1\ny = nope\n");
        REQUIRE(files::utime((root + "/edit.py").c_str(), 0, mtime + 1000000000, false) == 0);

        FileAnalysis const& second = workspace.file("edit.py");
        REQUIRE(second.ok());
        REQUIRE(second.source == "x = 1\ny = nope\n");
        REQUIRE(codes_of(second.diagnostics) == std::vector<std::string>{"E-name-undefined"});
        // the entry was re-analysed, not kept: the cache key moved with the file
        REQUIRE(second.mtime_ns == mtime + 1000000000);

        // the same call again: the file did not change, the cache answers it (the entry is the
        // same one, the analysis was not made a second time)
        FileAnalysis const& third = workspace.file("edit.py");
        REQUIRE(&third == &second);
        REQUIRE(third.source == "x = 1\ny = nope\n");

        // the file changes again: the cache answers the new content, not the one it holds
        write_file(root + "/edit.py", "z = nope\n");
        REQUIRE(files::utime((root + "/edit.py").c_str(), 0, mtime + 2000000000, false) == 0);
        FileAnalysis const& fourth = workspace.file("edit.py");
        REQUIRE(fourth.source == "z = nope\n");
        REQUIRE(codes_of(fourth.diagnostics) == std::vector<std::string>{"E-name-undefined"});
        REQUIRE(fourth.mtime_ns == mtime + 2000000000);

        // the cache key is the pair (mtime, size): a file whose mtime was put back to the one the
        // entry holds but whose size changed is read again (the content is the new one). The new
        // content is longer than the one of the entry, so the two keys differ in their size
        int64_t const size_before = fourth.size;
        write_file(root + "/edit.py", std::string(4096, 'x') + "\n");
        REQUIRE(files::utime((root + "/edit.py").c_str(), 0, mtime, false) == 0);
        FileAnalysis const& fifth = workspace.file("edit.py");
        REQUIRE(fifth.source.size() == 4097);
        REQUIRE(fifth.mtime_ns == mtime);
        REQUIRE(fifth.size != size_before);

        // the same file, the mtime put back to the one of the entry and the size left as it is:
        // the two keys are equal, so the cache answers the analysis it holds (the entry is the
        // same one, the file was not read again)
        write_file(root + "/edit.py", std::string(4096, 'x') + "\n");
        REQUIRE(files::utime((root + "/edit.py").c_str(), 0, mtime, false) == 0);
        FileAnalysis const& sixth = workspace.file("edit.py");
        REQUIRE(&sixth == &fifth);
        REQUIRE(sixth.source.size() == 4097);

        fs::remove_all(root);
    }

    SECTION("a file of the root imports a sibling of the root") {
        // a root of its own, and the working directory is *not* it: the root is added to the
        // import paths, so `import b` finds root/b.py wherever the server was started
        std::string root = scratch_root("lython_mcp_workspace_import");
        write_file(root + "/a.py", "import b\n\nx = b.value\n");
        write_file(root + "/b.py", "value = 1\n");

        std::string const here = fs::current_path().generic_string();
        fs::current_path(fs::temp_directory_path());

        Workspace workspace(root);
        FileAnalysis const& analysis = workspace.file("a.py");
        REQUIRE(analysis.ok());
        REQUIRE(analysis.parsed);
        REQUIRE(analysis.diagnostics.empty());

        fs::current_path(here);
        fs::remove_all(root);
    }

    SECTION("the lexer of an entry still reads the source after file() returned") {
        Workspace workspace(fixture_root());
        FileAnalysis const& analysis = workspace.file("clean.py");
        REQUIRE(analysis.ok());

        // the lexer keeps `AbstractBuffer&` (src/lexer/lexer.h): the buffer of the analysis must
        // outlive the call, or `source_line()` reads freed memory
        String line;
        bool   complete = false;
        REQUIRE(analysis.lex->source_line(2, line, complete));
        REQUIRE(complete);
        REQUIRE(line == "VALUE = 1");

        // the printers read the same line through the buffer of the analysis
        String from_buffer;
        bool   buffer_complete = false;
        REQUIRE(analysis.reader->source_line(2, from_buffer, buffer_complete));
        REQUIRE(from_buffer == "VALUE = 1");
    }

    SECTION("a symbolic link out of the root is refused, and refused again once it is back") {
        std::string root = scratch_root("lython_mcp_workspace_symlink");
        fs::path    out  = fs::temp_directory_path() / "lython_mcp_outside.py";
        fs::remove(out);
        write_file(out.generic_string(), "x = nope\n");
        fs::path link = fs::path(root) / "linked.py";
        fs::remove(link);
        fs::create_symlink(out, link);

        Workspace workspace(root);
        FileAnalysis const& refused = workspace.file("linked.py");
        REQUIRE_FALSE(refused.ok());
        REQUIRE(refused.error.find("outside the workspace") != std::string::npos);

        // the link is re-pointed inside the root: the entry of the earlier refusal is not answered
        // again, the file is read and analysed
        fs::remove(link);
        write_file(link.generic_string(), "y = 1\n");
        FileAnalysis const& read = workspace.file("linked.py");
        REQUIRE(read.ok());
        REQUIRE(read.parsed);
        REQUIRE(read.diagnostics.empty());
        REQUIRE(read.source == "y = 1\n");

        fs::remove(link);
        fs::remove(out);
        fs::remove_all(root);
    }

    SECTION("two roots whose names share a prefix") {
        std::string root  = scratch_root("lython_mcp_proj");
        std::string other = scratch_root("lython_mcp_proj2");
        write_file(root + "/inside.py", "x = 1\n");
        write_file(other + "/outside.py", "y = nope\n");

        Workspace workspace(root);
        FileAnalysis const& inside = workspace.file("inside.py");
        REQUIRE(inside.ok());

        // "../lython_mcp_proj2/outside.py" stays under the root as a text, but resolves outside it
        FileAnalysis const& sibling = workspace.file("../lython_mcp_proj2/outside.py");
        REQUIRE_FALSE(sibling.ok());
        REQUIRE(sibling.error.find("outside the workspace") != std::string::npos);

        fs::remove_all(root);
        fs::remove_all(other);
    }

    SECTION("a path outside the root is refused") {
        Workspace workspace(fixture_root());

        FileAnalysis const& absolute = workspace.file("/etc/passwd");
        REQUIRE_FALSE(absolute.ok());
        REQUIRE(absolute.error.find("outside the workspace") != std::string::npos);
        REQUIRE(absolute.diagnostics.empty());

        FileAnalysis const& escaping = workspace.file("../etc/passwd");
        REQUIRE_FALSE(escaping.ok());
        REQUIRE(escaping.error.find("outside the workspace") != std::string::npos);

        // the same refusal the second time: the entry is kept, the path is not resolved again
        FileAnalysis const& again = workspace.file("/etc/passwd");
        REQUIRE_FALSE(again.ok());
        REQUIRE(again.error == absolute.error);

        // a file of the root that is not there is a read error, not a refusal
        FileAnalysis const& missing = workspace.file("nope.py");
        REQUIRE_FALSE(missing.ok());
        REQUIRE(missing.error.find("cannot stat") != std::string::npos);
    }

    SECTION("every .py / .ly file of the root is walked") {
        Workspace workspace(fixture_root());
        std::vector<std::string> files = workspace.python_files();
        REQUIRE(files == std::vector<std::string>{"clean.py", "import.py", "syntax.py"});
    }
}

TEST_CASE("MCP_tool_diagnostics") {
    outlog().disable_all();

    SECTION("one clean file: an empty array") {
        Workspace workspace(fixture_root());
        ToolResult result = tool_diagnostics(workspace, json::parse(R"({"file": "clean.py"})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(result.summary == "0 error(s), 0 warning(s)");
        // the document of python's encoder (its default layout: ", " and ": " between the members)
        std::string const expected =
            "{\"diagnostics\": [], \"file\": \"clean.py\", \"parsed\": true, "
            "\"summary\": \"0 error(s), 0 warning(s)\"}";
        REQUIRE(json::dump(result.structured) == expected);
    }

    SECTION("the records of one file") {
        Workspace workspace(fixture_root());
        ToolResult result = tool_diagnostics(workspace, json::parse(R"({"file": "import.py"})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(result.summary == "1 error(s), 0 warning(s)");
        REQUIRE(member_text(result.structured, "file") == "import.py");
        REQUIRE(result.structured.find("parsed")->as_bool());
        json::Array const& diagnostics = result.structured.find("diagnostics")->as_array();
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(member_text(diagnostics[0], "code") == "E-import-module-not-found");
        REQUIRE(member_text(diagnostics[0], "file") == "import.py");
    }

    SECTION("all: every record of the root, sorted by (file, line)") {
        Workspace workspace(fixture_root());
        ToolResult result = tool_diagnostics(workspace, json::parse(R"({"all": true})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(result.summary == "2 error(s), 0 warning(s)");
        REQUIRE(result.structured.find("files")->as_int() == 3);
        // nothing was skipped: the summary of a complete walk stays the one of the records
        REQUIRE(result.structured.find("skipped")->as_array().empty());
        REQUIRE(member_text(result.structured, "summary") == "2 error(s), 0 warning(s)");

        json::Array const& diagnostics = result.structured.find("diagnostics")->as_array();
        REQUIRE(diagnostics.size() == 2);
        // sorted by file: import.py before syntax.py (clean.py has no record)
        REQUIRE(member_text(diagnostics[0], "file") == "import.py");
        REQUIRE(member_text(diagnostics[1], "file") == "syntax.py");
        REQUIRE(member_text(diagnostics[0], "code") == "E-import-module-not-found");
        REQUIRE(member_text(diagnostics[1], "code") == "E-syntax");
    }

    SECTION("a path outside the root is an isError result") {
        Workspace workspace(fixture_root());
        ToolResult result = tool_diagnostics(workspace, json::parse(R"({"file": "/etc/passwd"})"));

        REQUIRE(result.is_error);
        REQUIRE(result.summary.find("outside the workspace") != std::string::npos);
        REQUIRE(member_text(result.structured, "message").find("outside the workspace") != std::string::npos);
    }

    SECTION("a parameter of the wrong type or a missing one") {
        Workspace workspace(fixture_root());

        ToolResult number = tool_diagnostics(workspace, json::parse(R"({"file": 5})"));
        REQUIRE(number.is_error);
        REQUIRE(number.summary == "parameter 'file' must be a string");

        ToolResult none = tool_diagnostics(workspace, json::parse(R"({})"));
        REQUIRE(none.is_error);
        REQUIRE(none.summary.find("parameter 'file' is required") != std::string::npos);
    }

    SECTION("all: a file the workspace refuses is reported as skipped") {
        std::string root = scratch_root("lython_mcp_tool_all_skipped");
        write_file(root + "/clean.py", "x = 1\n");
        write_file(root + "/bad.py", "y = nope\n");
        fs::path out  = fs::temp_directory_path() / "lython_mcp_outside_tool.py";
        fs::remove(out);
        write_file(out.generic_string(), "z = nope\n");
        fs::path link = fs::path(root) / "linked.py";
        fs::remove(link);
        fs::create_symlink(out, link);

        Workspace workspace(root);
        ToolResult result = tool_diagnostics(workspace, json::parse(R"({"all": true})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(result.structured.find("files")->as_int() == 3);
        // the record of the file that was read, the link is not analysed at all
        json::Array const& diagnostics = result.structured.find("diagnostics")->as_array();
        REQUIRE(diagnostics.size() == 1);
        REQUIRE(member_text(diagnostics[0], "code") == "E-name-undefined");

        json::Array const& skipped = result.structured.find("skipped")->as_array();
        REQUIRE(skipped.size() == 1);
        // the file is named as the workspace read it: the target of the link, outside the root
        REQUIRE(member_text(skipped[0], "file").find("lython_mcp_outside_tool.py") != std::string::npos);
        REQUIRE(member_text(skipped[0], "error").find("outside the workspace") != std::string::npos);
        // the summary says the walk was incomplete
        REQUIRE(member_text(result.structured, "summary") ==
                "1 error(s), 0 warning(s), 1 file(s) skipped");

        fs::remove(link);
        fs::remove(out);
        fs::remove_all(root);
    }

    SECTION("the tool table and the call") {
        json::Array tools = tool_descriptions();
        REQUIRE(tools.size() == 1);
        REQUIRE(member_text(tools[0], "name") == "diagnostics");

        // the parameters are a JSON schema: every property carries its type
        json::Value const& schema = *tools[0].find("inputSchema");
        REQUIRE(member_text(schema, "type") == "object");
        json::Value const& properties = *schema.find("properties");
        REQUIRE(member_text(*properties.find("file"), "type") == "string");
        REQUIRE(member_text(*properties.find("all"), "type") == "boolean");
        REQUIRE_FALSE(member_text(*properties.find("file"), "description").empty());

        Workspace workspace(fixture_root());
        json::Value call = json::parse(R"({"name": "diagnostics",
                                          "arguments": {"file": "clean.py"}})");
        json::Value answer = tool_call(workspace, call);

        REQUIRE(answer.find("isError")->as_bool() == false);
        REQUIRE(answer.find("content")->as_array().size() == 1);
        REQUIRE(member_text(answer.find("content")->as_array()[0], "text") == "0 error(s), 0 warning(s)");
        REQUIRE(member_text(*answer.find("structuredContent"), "file") == "clean.py");

        // an unknown tool is an isError result, not a protocol error
        json::Value unknown = tool_call(workspace, json::parse(R"({"name": "nope"})"));
        REQUIRE(unknown.find("isError")->as_bool());
        REQUIRE(member_text(unknown.find("content")->as_array()[0], "text") == "unknown tool: nope");
    }
}