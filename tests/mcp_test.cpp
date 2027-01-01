// The analysis cache of `lython mcp` (src/mcp/workspace) and its tools (src/mcp/tools): the
// fixture of tests/mcp/proj is the one of the `lython_mcp` ctest, the other cases build their own
// root under the temporary directory (as tests/rvm_library_test.cpp does).

#include <catch2/catch_all.hpp>

#include "diagnostics.h"
#include "json/json.h"
#include "mcp/tools.h"
#include "mcp/workspace.h"
#include "os/files.h"
#include "tooling/query.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

using namespace lython;
using namespace lython::mcp;

namespace {

// the fixture of the `lython_mcp` ctest: one clean file, one that does not parse, one importing a
// module that is not there, the package module `outline` and `show` read, the fixture of the usage
// tracing tools (`trace.py`) and the fixture of the bound on the source line (`long_line.py`)
std::string fixture_root() {
    return (fs::path(LY_MCP_FIXTURE) / "proj").generic_string();
}

// a copy of the fixture under the temporary directory: the cases that write into the root of the
// tools (the file of a long line, a symbolic link out of it) copy it first, so the tree of the
// source stays the one the `lython_mcp` ctest reads
std::string fixture_copy(char const* name) {
    std::string root = scratch_root(name);
    fs::copy_directory(fs::path(fixture_root()), fs::path(root));
    return root;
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

// the number of UTF-8 characters of a text (the continuation bytes of a sequence are not counted)
std::size_t utf8_length(std::string const& text) {
    std::size_t count = 0;
    for (unsigned char byte: text) {
        if ((byte & 0xC0) != 0x80) {
            count += 1;
        }
    }
    return count;
}

// the codes of a list of records, in order
std::vector<std::string> codes_of(Array<Diagnostic> const& diagnostics) {
    std::vector<std::string> out;
    for (Diagnostic const& diagnostic: diagnostics) {
        out.push_back(std::string(diagnostic.code.data(), diagnostic.code.size()));
    }
    return out;
}

// the array of a member of a JSON object (an absent member or one that is not an array fails the
// REQUIRE)
json::Array const& member_array(json::Value const& value, char const* key) {
    json::Value const* member = value.find(key);
    REQUIRE(member != nullptr);
    REQUIRE(member->is_array());
    return member->as_array();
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
        REQUIRE(files == std::vector<std::string>{"clean.py", "import.py", "long_line.py", "pkg/mod.py",
                                                  "syntax.py", "trace.py"});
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
        // the five files of the fixture: clean.py, import.py, pkg/mod.py, syntax.py and trace.py
        // (long_line.py is the fixture of the bound on the source line of the tools, and the case
        // that reads it copies the fixture first: the tree of the source keeps five files)
        REQUIRE(result.structured.find("files")->as_int() == 5);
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
        // the file is named as the walk found it: the link itself, not the target it resolves to
        REQUIRE(member_text(skipped[0], "file") == "linked.py");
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
        // the table of the server: the four that read the analysis cache (`outline`, `show`,
        // `diagnostics`, `type_of`) and the six usage tracing ones, every one with its schema
        REQUIRE(tools.size() == 10);
        REQUIRE(member_text(tools[0], "name") == "outline");
        REQUIRE(member_text(tools[1], "name") == "show");
        REQUIRE(member_text(tools[2], "name") == "diagnostics");
        REQUIRE(member_text(tools[3], "name") == "type_of");
        REQUIRE(member_text(tools[4], "name") == "find_definition");
        REQUIRE(member_text(tools[5], "name") == "find_references");
        REQUIRE(member_text(tools[6], "name") == "callers");
        REQUIRE(member_text(tools[7], "name") == "callees");
        REQUIRE(member_text(tools[8], "name") == "call_paths");
        REQUIRE(member_text(tools[9], "name") == "unused");
        for (json::Value const& tool: tools) {
            REQUIRE_FALSE(member_text(tool, "description").empty());
        }

        // every usage tracing tool takes the file to trace and the bound of the answer
        for (int i = 4; i < 10; i++) {
            json::Value const& properties = *tools[i].find("inputSchema")->find("properties");
            REQUIRE(member_text(*properties.find("file"), "type") == "string");
            REQUIRE(member_text(*properties.find("max_results"), "type") == "integer");
            json::Array const& required =
                    tools[i].find("inputSchema")->find("required")->as_array();
            REQUIRE_FALSE(required.empty());
            REQUIRE(required[0].is_string());
            REQUIRE(required[0].as_string() == "file");
        }
        // `callers` and `callees` walk the call graph
        for (int i = 6; i < 8; i++) {
            json::Value const& properties = *tools[i].find("inputSchema")->find("properties");
            REQUIRE(member_text(*properties.find("function"), "type") == "string");
            REQUIRE(member_text(*properties.find("depth"), "type") == "integer");
        }

        // the parameters are a JSON schema: every property carries its type
        json::Value const& schema = *tools[2].find("inputSchema");
        REQUIRE(member_text(schema, "type") == "object");
        json::Value const& properties = *schema.find("properties");
        REQUIRE(member_text(*properties.find("file"), "type") == "string");
        REQUIRE(member_text(*properties.find("all"), "type") == "boolean");
        REQUIRE_FALSE(member_text(*properties.find("file"), "description").empty());

        json::Value const& outline_schema = *tools[0].find("inputSchema");
        REQUIRE(member_text(*outline_schema.find("properties")->find("file"), "type") == "string");
        json::Value const& show_schema = *tools[1].find("inputSchema");
        REQUIRE(member_text(*show_schema.find("properties")->find("symbol"), "type") == "string");

        json::Value const& type_schema = *tools[3].find("inputSchema");
        json::Value const& type_properties = *type_schema.find("properties");
        REQUIRE(member_text(*type_properties.find("file"), "type") == "string");
        REQUIRE(member_text(*type_properties.find("line"), "type") == "integer");
        REQUIRE(member_text(*type_properties.find("col"), "type") == "integer");
        REQUIRE(member_text(*type_properties.find("symbol"), "type") == "string");
        // the parameters are all optional: a call gives either a position or a symbol
        REQUIRE(type_schema.find("required")->as_array().empty());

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

TEST_CASE("MCP_usage_tracing_tools") {
    outlog().disable_all();

    // the fixture of the usage tracing tools: tests/mcp/proj/trace.py, a module with the call chain
    // `start -> middle -> target`, a method that calls `middle` and a definition nothing refers to
    Workspace workspace(fixture_root());

    SECTION("find_definition: the definition of a name, and of the name at a position") {
        ToolResult result = tool_find_definition(
                workspace, json::parse(R"({"file": "trace.py", "symbol": "target"})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& definitions = member_array(result.structured, "definitions");
        REQUIRE(definitions.size() == 1);
        REQUIRE(member_text(definitions[0], "name") == "target");
        REQUIRE(member_text(definitions[0], "kind") == "function");
        REQUIRE(member_text(definitions[0], "signature") == "def target(a, b = 1)");
        // the tail every answer carries
        REQUIRE(result.structured.find("truncated")->as_bool() == false);
        REQUIRE(result.structured.find("total")->as_int() == 1);
        REQUIRE(result.structured.find("max_results")->as_int() == tooling::MAX_RESULTS);
        REQUIRE(member_array(result.structured, "unresolved").empty());

        // a position: the 1-based line and the 0-based column of the call `target(1)` of `middle`
        ToolResult at = tool_find_definition(
                workspace, json::parse(R"({"file": "trace.py", "line": 15, "col": 4})"));
        REQUIRE_FALSE(at.is_error);
        REQUIRE(member_array(at.structured, "definitions").size() == 1);

        // a name that is not there answers no definition and a note, never a failure
        ToolResult missing = tool_find_definition(
                workspace, json::parse(R"({"file": "trace.py", "symbol": "nope"})"));
        REQUIRE_FALSE(missing.is_error);
        REQUIRE(member_array(missing.structured, "definitions").empty());

        // neither a symbol nor a position: the tool asks for one
        ToolResult nothing = tool_find_definition(
                workspace, json::parse(R"({"file": "trace.py"})"));
        REQUIRE(nothing.is_error);
        REQUIRE(member_text(nothing.structured, "message") == "give 'symbol' or 'line'/'col'");
    }

    SECTION("find_references: the uses of a name, filtered by kind") {
        ToolResult result = tool_find_references(
                workspace,
                json::parse(R"({"file": "trace.py", "symbol": "target", "kind": "call"})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& uses = member_array(result.structured, "uses");
        REQUIRE(uses.size() == 1);
        REQUIRE(member_text(uses[0], "kind") == "call");
        REQUIRE(member_text(uses[0], "enclosing") == "middle");
        REQUIRE(member_text(uses[0], "line") == "    target(1)");
        REQUIRE(uses[0].find("resolved")->as_bool());
        // the tail: one use, one definition, the answer holds it all, so it is not truncated
        REQUIRE(member_array(result.structured, "uses").size() == 1);
        REQUIRE(result.structured.find("total")->as_int() == 1);
        REQUIRE_FALSE(result.structured.find("truncated")->as_bool());

        // a name the symbol table does not have is required, not optional
        ToolResult missing = tool_find_references(
                workspace, json::parse(R"({"file": "trace.py"})"));
        REQUIRE(missing.is_error);
        REQUIRE(member_text(missing.structured, "message") == "parameter 'symbol' is required");
    }

    SECTION("callers and callees: the edges of the call graph, bounded by depth") {
        ToolResult result = tool_callers(
                workspace,
                json::parse(R"({"file": "trace.py", "function": "target", "depth": 2})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& callers = member_array(result.structured, "callers");
        REQUIRE(callers.size() == 3);
        // `middle` calls `target` at depth 1, `start` and `Box.open` call `middle` at depth 2
        REQUIRE(member_text(callers[0], "name") == "middle");
        REQUIRE(callers[0].find("depth")->as_int() == 1);
        REQUIRE(member_text(member_array(callers[0], "sites")[0], "arguments") == "(1)");
        REQUIRE(member_text(callers[1], "name") == "start");
        REQUIRE(callers[1].find("depth")->as_int() == 2);

        ToolResult down = tool_callees(
                workspace, json::parse(R"({"file": "trace.py", "function": "start"})"));
        REQUIRE_FALSE(down.is_error);
        json::Array const& callees = member_array(down.structured, "callees");
        REQUIRE(callees.size() == 1);
        REQUIRE(member_text(callees[0], "name") == "middle");

        // the depth of the query is 1..5: a value out of that range is an isError result
        ToolResult deep = tool_callers(
                workspace,
                json::parse(R"({"file": "trace.py", "function": "target", "depth": 9})"));
        REQUIRE(deep.is_error);
        REQUIRE(member_text(deep.structured, "message") ==
                "parameter 'depth' must be between 1 and 5");
    }

    SECTION("call_paths: the chains that reach a function from another one") {
        ToolResult result = tool_call_paths(
                workspace,
                json::parse(R"({"file": "trace.py", "from": "start", "to": "target"})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& paths = member_array(result.structured, "paths");
        REQUIRE(paths.size() == 1);
        json::Array const& path = paths[0].as_array();
        REQUIRE(path.size() == 3);
        // a path is an array of names, not an object: the text of each of them
        REQUIRE(path[0].is_string());
        REQUIRE(path[0].as_string() == "start");
        REQUIRE(path[1].as_string() == "middle");
        REQUIRE(path[2].as_string() == "target");
    }

    SECTION("unused: the definitions nothing refers to") {
        ToolResult result = tool_unused(workspace, json::parse(R"({"file": "trace.py"})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& functions = member_array(result.structured, "functions");
        std::vector<std::string> names;
        for (json::Value const& entry: functions) {
            names.push_back(member_text(entry, "name"));
        }
        // `never_used` is called by nothing; `start` is the entry point of the file and no other
        // definition calls it, so it is unused too. `target` and `middle` are called
        REQUIRE(std::find(names.begin(), names.end(), "never_used") != names.end());
        REQUIRE(std::find(names.begin(), names.end(), "start") != names.end());
        REQUIRE(std::find(names.begin(), names.end(), "target") == names.end());
        REQUIRE(std::find(names.begin(), names.end(), "middle") == names.end());

        json::Array const& classes = member_array(result.structured, "classes");
        REQUIRE(classes.size() == 1);
        REQUIRE(member_text(classes[0], "name") == "Box");
    }

    SECTION("the file: confined to the root, and it must parse") {
        // a path outside the root: the confinement of `Workspace::file`, an isError result
        ToolResult outside = tool_find_references(
                workspace, json::parse(R"({"file": "/etc/passwd", "symbol": "x"})"));
        REQUIRE(outside.is_error);
        REQUIRE(member_text(outside.structured, "message").find("outside the workspace") !=
                std::string::npos);

        // a file that did not parse: sema never ran on it, its names cannot be traced
        ToolResult broken = tool_find_references(
                workspace, json::parse(R"({"file": "syntax.py", "symbol": "x"})"));
        REQUIRE(broken.is_error);
        REQUIRE(member_text(broken.structured, "message") ==
                "the file has syntax errors, its names cannot be traced");

        // a file that is not there
        ToolResult missing = tool_find_references(
                workspace, json::parse(R"({"file": "nope.py", "symbol": "x"})"));
        REQUIRE(missing.is_error);
        REQUIRE(member_text(missing.structured, "message").find("nope.py") != std::string::npos);
    }

    SECTION("the source line is bounded on a character boundary") {
        // a copy of the fixture: the file of the long line is written here, the tree of the source
        // is not touched
        std::string root = fixture_copy("lython_mcp_tool_long_line");
        Workspace   copy(root);
        // tests/mcp/proj/long_line.py: the use of `wide` is on a line of 300 characters (600 bytes,
        // every one of them two bytes long), so the answer holds 200 of them and `...` is appended.
        // The cut is made on a character boundary: the text is valid UTF-8 and holds 203 characters
        // (200 + the three of `...`)
        ToolResult result = tool_find_references(
                copy, json::parse(R"({"file": "long_line.py", "symbol": "wide", "kind": "call"})"));

        REQUIRE_FALSE(result.is_error);
        json::Array const& uses = member_array(result.structured, "uses");
        REQUIRE(uses.size() == 1);
        std::string const line = member_text(uses[0], "line");
        REQUIRE(line.size() > 200);
        REQUIRE(line.find("...") != std::string::npos);
        // 200 characters of the line, then the three of the marker: 203 in all
        REQUIRE(utf8_length(line) == 203);
        REQUIRE(line.compare(0, 11, "    wide(1)") == 0);
        REQUIRE(line.compare(line.size() - 3, 3, "...") == 0);

        fs::remove_all(root);
    }

    SECTION("the imports of the index are confined to the root") {
        // a root of its own: `a.py` imports `b`, which is a symbolic link to a file outside it
        std::string root = scratch_root("lython_mcp_tool_import_escape");
        fs::path    out  = fs::temp_directory_path() / "lython_mcp_tool_outside.py";
        fs::remove(out);
        write_file(out.generic_string(), "SECRET_TOKEN = \"hunter2-outside-root\"\n");
        fs::path link = fs::path(root) / "b.py";
        fs::remove(link);
        fs::create_symlink(out, link);
        write_file(root + "/a.py", "import b\n\nx = b.SECRET_TOKEN\n");

        // the working directory is not one of the import paths either: a module of the directory the
        // server was started in is not a module of the root
        std::string const here = fs::current_path().generic_string();
        write_file(here + "/lython_mcp_cwd_module.py", "CWD_TOKEN = \"from-the-cwd\"\n");
        write_file(root + "/c.py", "import lython_mcp_cwd_module\n\ny = 1\n");

        Workspace workspace(root);
        ToolResult result = tool_find_references(
                workspace, json::parse(R"({"file": "a.py", "symbol": "x"})"));

        REQUIRE_FALSE(result.is_error);
        // the link out of the root is not read: the import is a module that was not found, and no
        // line of the file outside the root reaches the answer
        json::Array const& notes = member_array(result.structured, "unresolved");
        bool              noted = false;
        for (json::Value const& note: notes) {
            REQUIRE(note.is_string());
            REQUIRE(note.as_string().find("`b` was not found") != std::string::npos);
            noted = true;
        }
        REQUIRE(noted);
        std::string const dump = json::dump(result.structured);
        REQUIRE(dump.find("hunter2-outside-root") == std::string::npos);

        // a module of the working directory is not read either
        ToolResult cwd = tool_find_definition(
                workspace, json::parse(R"({"file": "c.py", "symbol": "CWD_TOKEN"})"));
        REQUIRE_FALSE(cwd.is_error);
        REQUIRE(member_array(cwd.structured, "definitions").empty());
        // the note says the module was not found, whatever directory it sits in
        bool cwd_noted = false;
        for (json::Value const& note: member_array(cwd.structured, "unresolved")) {
            cwd_noted = cwd_noted ||
                        note.as_string().find("`lython_mcp_cwd_module` was not found") !=
                        std::string::npos;
        }
        REQUIRE(cwd_noted);

        fs::remove(link);
        fs::remove(out);
        fs::remove(here + "/lython_mcp_cwd_module.py");
        fs::remove_all(root);
    }

    SECTION("the imports of the index are looked up in the root and in the import paths") {
        // a root of its own with a package in a subdirectory: `pkg/inner.py` is imported by
        // `pkg/outer.py`, and the server was started in another directory
        std::string root = scratch_root("lython_mcp_tool_import_paths");
        fs::create_directories(fs::path(root) / "pkg");
        write_file(root + "/pkg/inner.py", "INNER = 1\n");
        write_file(root + "/pkg/outer.py", "import pkg.inner\n\nuse = pkg.inner.INNER\n");

        // the extra import path of the server (`lython mcp --path`): a module of it is read
        std::string extra = scratch_root("lython_mcp_tool_import_extra");
        write_file(extra + "/extra.py", "EXTRA = 1\n");
        write_file(root + "/uses_extra.py", "import extra\n\nuse = extra.EXTRA\n");

        Workspace workspace(root);
        workspace.add_import_path(extra);

        ToolResult result = tool_find_definition(
                workspace, json::parse(R"({"file": "pkg/outer.py", "symbol": "INNER"})"));
        REQUIRE_FALSE(result.is_error);
        json::Array const& definitions = member_array(result.structured, "definitions");
        REQUIRE(definitions.size() == 1);
        REQUIRE(member_text(definitions[0], "name") == "INNER");

        ToolResult path = tool_find_definition(
                workspace, json::parse(R"({"file": "uses_extra.py", "symbol": "EXTRA"})"));
        REQUIRE_FALSE(path.is_error);
        json::Array const& extra_definitions = member_array(path.structured, "definitions");
        REQUIRE(extra_definitions.size() == 1);
        REQUIRE(member_text(extra_definitions[0], "name") == "EXTRA");

        fs::remove_all(root);
        fs::remove_all(extra);
    }
}

TEST_CASE("MCP_tool_outline_show") {
    outlog().disable_all();

    // the fixture of tests/mcp/proj/pkg/mod.py: a package module holding a class with a variable,
    // a method and a nested class, a function and a variable of its own
    Workspace workspace(fixture_root());

    SECTION("the outline of a file: the classes, the methods, the functions and the variables") {
        ToolResult result = tool_outline(workspace, json::parse(R"({"file": "pkg/mod.py"})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "file") == "pkg/mod.py");
        REQUIRE(member_text(result.structured, "module") == "pkg.mod");

        json::Array const& classes = member_array(result.structured, "classes");
        REQUIRE(classes.size() == 2);
        REQUIRE(member_text(classes[0], "name") == "C");
        REQUIRE(member_text(classes[0], "qualified_name") == "pkg.mod.C");
        REQUIRE(classes[0].find("lineno")->as_int() == 4);
        REQUIRE(classes[0].find("end_lineno")->as_int() == 12);
        REQUIRE(classes[0].find("col_offset")->as_int() == 0);
        // a class is written `name(bases...)`: here it has no base of its own
        REQUIRE(member_text(classes[0], "signature") == "C()");
        REQUIRE(member_text(classes[0], "type") == "Type");
        // the nested class is qualified through its own: `pkg.mod.C.Inner`
        REQUIRE(member_text(classes[1], "qualified_name") == "pkg.mod.C.Inner");
        REQUIRE(classes[1].find("lineno")->as_int() == 10);
        REQUIRE(classes[1].find("end_lineno")->as_int() == 12);
        REQUIRE(member_text(classes[1], "signature") == "Inner()");

        json::Array const& functions = member_array(result.structured, "functions");
        // `top`, `use` (the call `type_of` reads a position of) and the four shapes of a signature
        REQUIRE(functions.size() == 6);
        REQUIRE(member_text(functions[0], "name") == "top");
        REQUIRE(member_text(functions[0], "qualified_name") == "pkg.mod.top");
        REQUIRE(functions[0].find("lineno")->as_int() == 15);
        REQUIRE(functions[0].find("end_lineno")->as_int() == 16);
        REQUIRE(member_text(functions[0], "signature") == "(z)");
        // the markers of python's own signature are their own elements of the signature:
        // `def f(a, /, b)` is `(a, /, b)`, `def f(a, /)` is `(a, /)`, `def f(*, b)` is `(*, b)`
        REQUIRE(member_text(functions[1], "name") == "use");
        REQUIRE(member_text(functions[1], "qualified_name") == "pkg.mod.use");
        REQUIRE(member_text(functions[1], "signature") == "()");
        REQUIRE(functions[1].find("end_lineno")->as_int() == 27);
        REQUIRE(member_text(functions[2], "name") == "posonly");
        REQUIRE(member_text(functions[2], "signature") == "(a, /, b)");
        REQUIRE(member_text(functions[3], "name") == "only");
        REQUIRE(member_text(functions[3], "signature") == "(a, /)");
        REQUIRE(member_text(functions[4], "name") == "kwonly");
        REQUIRE(member_text(functions[4], "signature") == "(*, b)");
        REQUIRE(member_text(functions[5], "name") == "both");
        REQUIRE(member_text(functions[5], "signature") == "(a, /, *, b)");

        json::Array const& methods = member_array(result.structured, "methods");
        REQUIRE(methods.size() == 2);
        REQUIRE(member_text(methods[0], "qualified_name") == "pkg.mod.C.m");
        REQUIRE(methods[0].find("lineno")->as_int() == 7);
        REQUIRE(methods[0].find("end_lineno")->as_int() == 8);
        REQUIRE(methods[0].find("col_offset")->as_int() == 4);
        // the signature is built out of the `Arguments`: the default, the `*args`, the keyword
        // only `b`, the `**kw` and the arrow
        REQUIRE(member_text(methods[0], "signature") == "(self, a: int = 2, *args, b, **kw) -> str");
        REQUIRE(member_text(methods[1], "qualified_name") == "pkg.mod.C.Inner.im");
        REQUIRE(member_text(methods[1], "signature") == "(self)");

        json::Array const& variables = member_array(result.structured, "variables");
        // the variable of the class and the one of the module
        REQUIRE(variables.size() == 2);
        REQUIRE(member_text(variables[0], "qualified_name") == "pkg.mod.C.x");
        REQUIRE(variables[0].find("lineno")->as_int() == 5);
        REQUIRE(member_text(variables[1], "qualified_name") == "pkg.mod.VALUE");
        REQUIRE(variables[1].find("lineno")->as_int() == 48);

        // the members of `object` are not listed: the class holds what its own body defines
        for (json::Value const& entry: methods) {
            std::string const name = member_text(entry, "name");
            REQUIRE(name != "__init__");
            REQUIRE(name.find("__") == std::string::npos);
        }
    }

    SECTION("a file that is not there is an isError result") {
        ToolResult result = tool_outline(workspace, json::parse(R"({"file": "nope.py"})"));
        REQUIRE(result.is_error);
        REQUIRE(result.summary.find("cannot stat") != std::string::npos);

        ToolResult none = tool_outline(workspace, json::parse(R"({})"));
        REQUIRE(none.is_error);
        REQUIRE(none.summary.find("parameter 'file' is required") != std::string::npos);
    }

    SECTION("the source of one symbol, under any of its names") {
        // the whole qualified name, the one without the package and the bare one: the same symbol
        std::vector<std::string> const names = {"pkg.mod.C.m", "mod.C.m", "C.m"};
        for (std::string const& name: names) {
            json::Object arguments;
            arguments.emplace_back("symbol", json::Value(name));
            ToolResult result = tool_show(
                workspace, json::parse(std::string(json::dump(json::Value(std::move(arguments))))));
            REQUIRE_FALSE(result.is_error);
            REQUIRE(member_text(result.structured, "qualified_name") == "pkg.mod.C.m");
            REQUIRE(member_text(result.structured, "file") == "pkg/mod.py");
            REQUIRE(result.structured.find("lineno")->as_int() == 7);
            REQUIRE(result.structured.find("end_lineno")->as_int() == 8);
            REQUIRE(member_text(result.structured, "source") ==
                    "    def m(self, a: int = 2, *args, b, **kw) -> str:\n        return \"m\"");
        }
    }

    SECTION("a variable is shown through the statement that binds it") {
        ToolResult result = tool_show(workspace, json::parse(R"({"symbol": "pkg.mod.VALUE"})"));
        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "qualified_name") == "pkg.mod.VALUE");
        REQUIRE(result.structured.find("lineno")->as_int() == 48);
        REQUIRE(result.structured.find("end_lineno")->as_int() == 48);
        REQUIRE(member_text(result.structured, "source") == "VALUE = 1");
    }

    SECTION("a symbol of another file resolves to the file it is in") {
        ToolResult result = tool_show(workspace, json::parse(R"({"symbol": "clean.VALUE"})"));
        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "file") == "clean.py");
    }

    SECTION("an unknown symbol is an isError result naming it") {
        ToolResult result = tool_show(workspace, json::parse(R"({"symbol": "nope.nope"})"));
        REQUIRE(result.is_error);
        REQUIRE(result.summary == "unknown symbol: nope.nope");

        ToolResult none = tool_show(workspace, json::parse(R"({})"));
        REQUIRE(none.is_error);
        REQUIRE(none.summary.find("parameter 'symbol' is required") != std::string::npos);
    }

    SECTION("a name is matched on whole segments only") {
        // `od.C.m` ends with `C.m`, but the segment before it is `pkg.m`, not `pkg.mod`: the match
        // is on the segments, so the name is not the one of a symbol
        for (std::string const& name: {"od.C.m", "d.C.m", "g.mod.C.m"}) {
            json::Object arguments;
            arguments.emplace_back("symbol", json::Value(name));
            ToolResult result = tool_show(
                workspace, json::parse(std::string(json::dump(json::Value(std::move(arguments))))));
            REQUIRE(result.is_error);
            REQUIRE(result.summary == "unknown symbol: " + name);
        }
    }

    SECTION("a module name bound twice is one variable") {
        std::string root = scratch_root("lython_mcp_tool_twice");
        write_file(root + "/a.py", "x = 1\nx = 2\n");

        Workspace twice(root);
        ToolResult result = tool_outline(twice, json::parse(R"({"file": "a.py"})"));
        REQUIRE_FALSE(result.is_error);
        json::Array const& variables = member_array(result.structured, "variables");
        REQUIRE(variables.size() == 1);
        REQUIRE(member_text(variables[0], "qualified_name") == "a.x");

        fs::remove_all(root);
    }

    SECTION("the call of the two tools through `tool_call`") {
        json::Value outline = tool_call(workspace, json::parse(
                                            R"({"name": "outline", "arguments": {"file": "pkg/mod.py"}})"));
        REQUIRE(outline.find("isError")->as_bool() == false);
        REQUIRE(member_text(*outline.find("structuredContent"), "module") == "pkg.mod");

        json::Value show = tool_call(workspace, json::parse(
                                           R"({"name": "show", "arguments": {"symbol": "C.m"}})"));
        REQUIRE(show.find("isError")->as_bool() == false);
        REQUIRE(member_text(*show.find("structuredContent"), "qualified_name") == "pkg.mod.C.m");
    }
}

TEST_CASE("MCP_tool_type_of") {
    outlog().disable_all();

    Workspace workspace(fixture_root());

    // the document of a call, as `json::dump` writes it (python's encoder layout)
    auto call = [&](std::string const& arguments) {
        json::Object params;
        params.emplace_back("name", json::Value("type_of"));
        params.emplace_back("arguments", json::parse(arguments));
        return tool_call(workspace, json::parse(json::dump(json::Value(std::move(params)))));
    };

    SECTION("the type of the name at a position") {
        ToolResult result = tool_type_of(workspace, json::parse(
                                           R"({"file": "pkg/mod.py", "line": 48, "col": 0})"));
        REQUIRE_FALSE(result.is_error);
        // the document of the answer, in the order the tool writes it. The qualified name is the
        // one of the module level definition the name is: `VALUE = 1` of line 48
        REQUIRE(json::dump(result.structured) ==
                R"({"type": "i32", "qualified_name": "pkg.mod.VALUE", "file": "pkg/mod.py", )"
                R"("lineno": 48, "col": 0, "symbol": "VALUE"})");
        REQUIRE(result.summary == "i32");

        // the annotation of a parameter: the name of the annotation itself is the type
        ToolResult annotation = tool_type_of(workspace, json::parse(
                                           R"({"file": "pkg/mod.py", "line": 7, "col": 19})"));
        REQUIRE_FALSE(annotation.is_error);
        REQUIRE(member_text(annotation.structured, "type") == "Type");
        REQUIRE(member_text(annotation.structured, "symbol") == "int");
        // `int` is a builtin, not a symbol of the module: the qualified name is empty rather than
        // the name of a module binding that only shares its text
        REQUIRE(member_text(annotation.structured, "qualified_name") == "");
        REQUIRE(annotation.structured.find("lineno")->as_int() == 7);
        REQUIRE(annotation.structured.find("col")->as_int() == 19);

        // the name of a call is the name it is called on (`top` of `top(v)`, line 26): a use is not
        // a definition, so it has no qualified name - the symbol of the file is asked for by its
        // name (`{"symbol": "pkg.mod.top"}`)
        ToolResult called = tool_type_of(workspace, json::parse(
                                             R"({"file": "pkg/mod.py", "line": 26, "col": 4})"));
        REQUIRE_FALSE(called.is_error);
        REQUIRE(member_text(called.structured, "type") == "(None) -> None");
        REQUIRE(member_text(called.structured, "qualified_name") == "");
        REQUIRE(member_text(called.structured, "symbol") == "top");

        // the name passed to a call: the type of the parameter it is passed to. The argument of a
        // call is a name of the file when it is written as one (a literal is a Constant, not a
        // name), and a local of a function is not a symbol of the module
        ToolResult argument = tool_type_of(workspace, json::parse(
                                                  R"({"file": "pkg/mod.py", "line": 26, "col": 8})"));
        REQUIRE_FALSE(argument.is_error);
        REQUIRE(member_text(argument.structured, "type") == "int");
        REQUIRE(member_text(argument.structured, "symbol") == "v");
        REQUIRE(member_text(argument.structured, "qualified_name") == "");

        // a file of its own: a module level variable and a call of a function defined below it
        std::string root = scratch_root("lython_mcp_type_of_call");
        write_file(root + "/c.py",
                   "def g():\n"
                   "    return 1\n"
                   "\n"
                   "\n"
                   "W = 2\n"
                   "\n"
                   "\n"
                   "def h():\n"
                   "    return 2\n"
                   "\n"
                   "\n"
                   "h()\n");

        Workspace calls(root);
        // the definition of a variable is its own symbol: `W` of `W = 2` (line 5)
        ToolResult variable = tool_type_of(
                calls, json::parse(R"({"file": "c.py", "line": 5, "col": 0})"));
        REQUIRE_FALSE(variable.is_error);
        REQUIRE(member_text(variable.structured, "symbol") == "W");
        REQUIRE(member_text(variable.structured, "qualified_name") == "c.W");

        // the name of a call is the name it is called on: `h` of `h()` (line 12) is a use of the
        // function the module defines, so it has no qualified name - the symbol of the file is
        // asked for by its name (`{"symbol": "c.h"}`)
        ToolResult below = tool_type_of(
                calls, json::parse(R"({"file": "c.py", "line": 12, "col": 0})"));
        REQUIRE_FALSE(below.is_error);
        REQUIRE(member_text(below.structured, "type") == "() -> i32");
        REQUIRE(member_text(below.structured, "symbol") == "h");
        REQUIRE(member_text(below.structured, "qualified_name") == "");

        // the symbol of that function is asked for by its name, and it is the one `outline` and
        // `show` answer for
        ToolResult named = tool_type_of(
                calls, json::parse(R"({"file": "c.py", "symbol": "c.h"})"));
        REQUIRE_FALSE(named.is_error);
        REQUIRE(member_text(named.structured, "qualified_name") == "c.h");

        fs::remove_all(root);
    }

    SECTION("the walk reaches every shape of statement") {
        // the names are collected by walking the children the parser linked into the module: a
        // statement the walk does not reach would answer "no name at that position" for its names
        std::string root = scratch_root("lython_mcp_type_of_shapes");
        write_file(root + "/shapes.py",
                   "import os\n"
                   "from typing import Any as A\n"
                   "type Alias = int\n"
                   "del os\n"
                   "assert Alias, 'a'\n"
                   "with open('f') as fh:\n"
                   "    pass\n"
                   "try:\n"
                   "    pass\n"
                   "except ValueError as exc:\n"
                   "    raise RuntimeError('r') from exc\n"
                   "else:\n"
                   "    pass\n"
                   "finally:\n"
                   "    pass\n"
                   "while False:\n"
                   "    break\n"
                   "for i in range(3):\n"
                   "    pass\n"
                   "if False:\n"
                   "    pass\n"
                   "elif True:\n"
                   "    pass\n"
                   "else:\n"
                   "    pass\n"
                   "match 1:\n"
                   "    case 2 | 3 as guard:\n"
                   "        pass\n"
                   "    case [first, *rest]:\n"
                   "        pass\n"
                   "    case Point(x=0, y=1):\n"
                   "        pass\n"
                   "    case {'k': val}:\n"
                   "        pass\n"
                   "    case _:\n"
                   "        pass\n"
                   "lambda q: q\n"
                   "(a := 4)\n"
                   "yield 1\n"
                   "[n for n in range(3)]\n"
                   "{k: v for k, v in []}\n"
                   "f'{a}'\n"
                   "await g\n"
                   "global Alias\n"
                   "del fh\n");

        Workspace shapes(root);
        auto type_at = [&](int line, int col) {
            std::string params = "{\"file\": \"shapes.py\", \"line\": " + std::to_string(line) +
                                 ", \"col\": " + std::to_string(col) + "}";
            ToolResult result = tool_type_of(shapes, json::parse(params));
            REQUIRE_FALSE(result.is_error);
            return std::string(result.summary);
        };

        // the target of a `with ... as` (6, 18), the type of an `except ValueError as exc`
        // (10, 7), the target of a `for` (18, 4), the element of a comprehension (40, 7)
        REQUIRE(type_at(6, 18) == "unknown");
        REQUIRE(type_at(10, 7) == "Type");
        REQUIRE(type_at(18, 4) == "int");
        REQUIRE(type_at(40, 7) == "int");

        // a position of a pattern answers no name: the value of a mapping pattern is a Constant,
        // and the capture of a `case ... as` and the elements of a sequence pattern are not
        // `Name` nodes of this AST (the parser keeps them as patterns)
        ToolResult pattern = tool_type_of(
                shapes, json::parse(R"({"file": "shapes.py", "line": 33, "col": 12})"));
        REQUIRE(pattern.is_error);
        REQUIRE(pattern.summary == "no name at that position");

        // the target of an augmented assign and the name of a subscript, in a function of their
        // own (a `yield` and an `await` are not statements of a module)
        std::string second = scratch_root("lython_mcp_type_of_shapes2");
        write_file(second + "/more.py",
                   "def g():\n"
                   "    n = 1\n"
                   "    n += 2\n"
                   "    return n[0].attr\n");
        Workspace more(second);
        auto type_more = [&](int line, int col) {
            std::string params = "{\"file\": \"more.py\", \"line\": " + std::to_string(line) +
                                 ", \"col\": " + std::to_string(col) + "}";
            ToolResult result = tool_type_of(more, json::parse(params));
            REQUIRE_FALSE(result.is_error);
            return std::string(result.summary);
        };
        REQUIRE(type_more(3, 4) == "i32");
        REQUIRE(type_more(4, 11) == "i32");

        fs::remove_all(root);
        fs::remove_all(second);
    }

    SECTION("the innermost name of a position is the one answered for") {
        // two names whose ranges hold the same position: the smallest one wins
        Name outer;
        outer.id             = StringRef("outer");
        outer.lineno         = 3;
        outer.col_offset     = 0;
        outer.end_lineno     = 3;
        outer.end_col_offset = 8;

        Name inner;
        inner.id             = StringRef("inner");
        inner.lineno         = 3;
        inner.col_offset     = 2;
        inner.end_lineno     = 3;
        inner.end_col_offset = 5;

        std::vector<Name*> names{&outer, &inner};
        REQUIRE(name_at(names, 3, 4) == &inner);
        // outside the range of the inner one, the outer one holds the position
        REQUIRE(name_at(names, 3, 0) == &outer);
        REQUIRE(name_at(names, 3, 7) == &outer);
        // the end of the inner one is exclusive
        REQUIRE(name_at(names, 3, 5) == &outer);
        // the line is python's 1-based one and the column is 0-based, the end exclusive
        REQUIRE(name_at(names, 2, 4) == nullptr);
        REQUIRE(name_at(names, 3, 8) == nullptr);

        // a name alone, without an end, holds every column of its line past its start
        Name open;
        open.id         = StringRef("open");
        open.lineno     = 3;
        open.col_offset = 2;
        open.end_lineno = 3;
        std::vector<Name*> alone{&open};
        REQUIRE(name_at(alone, 3, 2) == &open);
        REQUIRE(name_at(alone, 3, 40) == &open);
        REQUIRE(name_at(alone, 3, 1) == nullptr);
    }

    SECTION("a name that shadows a module variable is not that variable") {
        std::string root = scratch_root("lython_mcp_type_of_scope");
        write_file(root + "/s.py",
                   "x: str = 'a'\n"
                   "y = 2\n"
                   "\n"
                   "\n"
                   "def g():\n"
                   "    x: int = 1\n"
                   "    return x\n"
                   "\n"
                   "\n"
                   "z = x\n"
                   "q = g()\n");

        Workspace scoped(root);
        // the module level `x` is a string and the symbol of the file it defines: `s.x`, the name
        // `outline` and `show` answer for
        ToolResult module_wide = tool_type_of(
                scoped, json::parse(R"({"file": "s.py", "line": 1, "col": 0})"));
        REQUIRE_FALSE(module_wide.is_error);
        REQUIRE(member_text(module_wide.structured, "type") == "str");
        REQUIRE(member_text(module_wide.structured, "symbol") == "x");
        REQUIRE(member_text(module_wide.structured, "qualified_name") == "s.x");

        // the `x` of the function is the local one: an int, and not the symbol of the module. The
        // name is matched by where it is written, never by its text, so the local is not the `x` of
        // the module that shadows it
        ToolResult local = tool_type_of(scoped, json::parse(R"({"file": "s.py", "line": 6, "col": 4})"));
        REQUIRE_FALSE(local.is_error);
        REQUIRE(member_text(local.structured, "type") == "int");
        REQUIRE(member_text(local.structured, "symbol") == "x");
        REQUIRE(member_text(local.structured, "qualified_name") == "");

        // the use of the local in the body of the function is the same answer
        ToolResult used = tool_type_of(scoped, json::parse(R"({"file": "s.py", "line": 7, "col": 11})"));
        REQUIRE_FALSE(used.is_error);
        REQUIRE(member_text(used.structured, "type") == "int");
        REQUIRE(member_text(used.structured, "qualified_name") == "");

        // the use of the module variable at the bottom of the file is the module variable: the
        // type is the one of the binding, not the one of the local that shadows it, and the name is
        // not the symbol it is assigned to (`z` of `z = x`)
        ToolResult shadowed = tool_type_of(scoped, json::parse(R"({"file": "s.py", "line": 10, "col": 4})"));
        REQUIRE_FALSE(shadowed.is_error);
        REQUIRE(member_text(shadowed.structured, "type") == "str");
        REQUIRE(member_text(shadowed.structured, "symbol") == "x");
        REQUIRE(member_text(shadowed.structured, "qualified_name") == "");

        // the definition of a name is its own symbol: `q` of `q = g()` is `s.q`
        ToolResult assigned = tool_type_of(scoped, json::parse(R"({"file": "s.py", "line": 11, "col": 0})"));
        REQUIRE_FALSE(assigned.is_error);
        REQUIRE(member_text(assigned.structured, "symbol") == "q");
        REQUIRE(member_text(assigned.structured, "qualified_name") == "s.q");

        // the `g` of that call is a use of the function the module defines: it is not a definition
        // of its own, so it has no qualified name (the symbol of the file is asked for by its name)
        ToolResult called = tool_type_of(scoped, json::parse(R"({"file": "s.py", "line": 11, "col": 4})"));
        REQUIRE_FALSE(called.is_error);
        REQUIRE(member_text(called.structured, "symbol") == "g");
        REQUIRE(member_text(called.structured, "qualified_name") == "");

        fs::remove_all(root);
    }

    SECTION("the type of one symbol") {
        // by symbol over the workspace, the way `show` resolves it
        ToolResult result = tool_type_of(workspace, json::parse(R"({"symbol": "C.m"})"));
        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "type") == "(C, int, None) -> str");
        REQUIRE(member_text(result.structured, "qualified_name") == "pkg.mod.C.m");
        REQUIRE(member_text(result.structured, "file") == "pkg/mod.py");
        REQUIRE(result.structured.find("lineno")->as_int() == 7);
        REQUIRE(result.structured.find("col")->as_int() == 4);
        REQUIRE(member_text(result.structured, "symbol") == "C.m");

        // the same symbol asked for in one file
        ToolResult one_file = tool_type_of(workspace, json::parse(
                                               R"({"file": "pkg/mod.py", "symbol": "pkg.mod.C.x"})"));
        REQUIRE_FALSE(one_file.is_error);
        REQUIRE(member_text(one_file.structured, "type") == "i32");
        REQUIRE(member_text(one_file.structured, "qualified_name") == "pkg.mod.C.x");

        // a name sema does not type is "unknown": the target of an assign of a class body, which
        // is not a binding of the module (the attribute of the class carries its type, but a
        // variable without an annotation has none)
        std::string root = scratch_root("lython_mcp_type_of_unknown");
        write_file(root + "/u.py", "class C:\n    y = 1\n\n\n");

        Workspace unknowns(root);
        ToolResult unknown = tool_type_of(unknowns, json::parse(
                                             R"({"file": "u.py", "line": 2, "col": 4})"));
        REQUIRE_FALSE(unknown.is_error);
        REQUIRE(member_text(unknown.structured, "type") == "unknown");
        REQUIRE(member_text(unknown.structured, "symbol") == "y");

        fs::remove_all(root);
    }

    SECTION("an unknown symbol is an isError result naming it") {
        ToolResult result = tool_type_of(workspace, json::parse(R"({"symbol": "nope.nope"})"));
        REQUIRE(result.is_error);
        REQUIRE(result.summary == "unknown symbol: nope.nope");

        ToolResult in_file = tool_type_of(workspace, json::parse(
                                               R"({"file": "pkg/mod.py", "symbol": "nope"})"));
        REQUIRE(in_file.is_error);
        REQUIRE(in_file.summary == "unknown symbol: nope");
    }

    SECTION("a position outside every name is an isError result") {
        ToolResult result = tool_type_of(workspace, json::parse(
                                             R"({"file": "pkg/mod.py", "line": 1, "col": 0})"));
        REQUIRE(result.is_error);
        REQUIRE(result.summary == "no name at that position");

        // a blank line of the file is not a name either
        ToolResult comment = tool_type_of(workspace, json::parse(
                                              R"({"file": "pkg/mod.py", "line": 21, "col": 4})"));
        REQUIRE(comment.is_error);
        REQUIRE(comment.summary == "no name at that position");
    }

    SECTION("a file that did not parse is an isError result") {
        ToolResult result = tool_type_of(workspace, json::parse(
                                             R"({"file": "syntax.py", "line": 3, "col": 11})"));
        REQUIRE(result.is_error);
        REQUIRE(result.summary.find("the file has syntax errors, its names have no type") !=
                std::string::npos);
        // the first record of the parser says why
        REQUIRE(result.summary.find("SyntaxError") != std::string::npos);

        // the same for a symbol of that file
        ToolResult symbol = tool_type_of(workspace, json::parse(
                                              R"({"file": "syntax.py", "symbol": "broken"})"));
        REQUIRE(symbol.is_error);
        REQUIRE(symbol.summary.find("the file has syntax errors") != std::string::npos);
    }

    SECTION("the parameters") {
        ToolResult none = tool_type_of(workspace, json::parse(R"({})"));
        REQUIRE(none.is_error);
        REQUIRE(none.summary == "parameter 'file' is required");

        ToolResult number = tool_type_of(workspace, json::parse(R"({"file": 5})"));
        REQUIRE(number.is_error);
        REQUIRE(number.summary == "parameter 'file' must be a string");

        ToolResult line = tool_type_of(workspace, json::parse(
                                            R"({"file": "pkg/mod.py", "line": 37})"));
        REQUIRE(line.is_error);
        REQUIRE(line.summary == "parameter 'col' is required with 'line'");

        ToolResult column = tool_type_of(workspace,
                                         json::parse(R"({"file": "pkg/mod.py", "line": 37, "col": "x"})"));
        REQUIRE(column.is_error);
        REQUIRE(column.summary == "parameter 'col' must be an integer");

        // a file without a position and without a symbol: there is no name to answer for
        ToolResult nothing = tool_type_of(workspace, json::parse(R"({"file": "pkg/mod.py"})"));
        REQUIRE(nothing.is_error);
        REQUIRE(nothing.summary == "give 'line'/'col' or 'symbol'");

        ToolResult outside = tool_type_of(workspace, json::parse(
                                              R"({"file": "/etc/passwd", "line": 1, "col": 0})"));
        REQUIRE(outside.is_error);
        REQUIRE(outside.summary.find("outside the workspace") != std::string::npos);
    }

    SECTION("the call of the tool through `tool_call`") {
        json::Value answer = call(R"({"file": "pkg/mod.py", "symbol": "pkg.mod.C.x"})");
        REQUIRE(answer.find("isError")->as_bool() == false);
        REQUIRE(member_text(*answer.find("structuredContent"), "type") == "i32");

        json::Value failed = call(R"({"symbol": "nope.nope"})");
        REQUIRE(failed.find("isError")->as_bool());
        REQUIRE(member_text(failed.find("content")->as_array()[0], "text") == "unknown symbol: nope.nope");
    }
}