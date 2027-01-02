// The analysis cache of `lython mcp` (src/mcp/workspace) and its tools (src/mcp/tools): the
// fixture of tests/mcp/proj is the one of the `lython_mcp` ctest, the other cases build their own
// root under the temporary directory (as tests/rvm_library_test.cpp does).

#include <catch2/catch_all.hpp>

#include "diagnostics.h"
#include "json/json.h"
#include "mcp/tools.h"
#include "mcp/workspace.h"
#include "os/files.h"
#include "sema/importlib.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <string>

namespace fs = std::filesystem;

using namespace lython;
using namespace lython::mcp;

namespace {

// the fixture of the `lython_mcp` ctest: one clean file, one that does not parse, one importing a
// module that is not there, one package module, one line of 311 characters and the module of the
// usage tracing tools of the `lython_mcp_tools` ctest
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

// the number of UTF-8 code points of a text: the continuation bytes of a multi byte sequence are
// not code points of their own (the bound of the tools counts code points, src/mcp/tools.cpp)
std::size_t code_point_length(std::string const& text) {
    std::size_t count = 0;
    for (unsigned char byte: text) {
        if ((byte & 0xC0) != 0x80) {
            count += 1;
        }
    }
    return count;
}

// the longest line of a text, without its line ending
std::string longest_line(std::string const& text) {
    std::string longest;
    std::size_t   start = 0;
    while (start <= text.size()) {
        std::size_t const end = text.find('\n', start);
        std::size_t const stop = end == std::string::npos ? text.size() : end;
        if (text.compare(start, stop - start, "\r") != 0 && stop - start > longest.size()) {
            longest = text.substr(start, stop - start);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return longest;
}

// the bound of one line, written out here so the assertion of the long line does not only repeat
// the numbers of the fixture: the `limit` code points of the text and `...`, cut on a code point
// boundary (src/mcp/tools.cpp, bounded_text)
std::string bounded_of(std::string const& text, std::size_t limit) {
    if (code_point_length(text) <= limit) {
        return text;
    }
    std::size_t cut  = 0;
    std::size_t seen = 0;
    while (cut < text.size() && seen < limit) {
        if ((static_cast<unsigned char>(text[cut]) & 0xC0) != 0x80) {
            seen += 1;
        }
        cut += 1;
        while (cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
            cut += 1;
        }
    }
    return text.substr(0, cut) + "...";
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

// the members of a document, read one after the other: the values of an array are not const, so
// the members are looked up through a const cast (`json::Value::find` is const only, and the
// references it returns outlive the temporary the caller may have made of the member above)
json::Value& member_of(json::Value const& value, char const* key) {
    json::Value const* member = value.find(key);
    REQUIRE(member != nullptr);
    return const_cast<json::Value&>(*member);
}

// the array of a member of a JSON object, by reference
json::Array& member_list(json::Value const& value, char const* key) {
    json::Value& member = member_of(value, key);
    REQUIRE(member.is_array());
    return member.as_array();
}

// the array of a member that holds an array of nodes: the export writes a single node as the node
// itself, so the caller reads the one node case as well (the array is built here, so it is held by
// the caller)
json::Array node_list(json::Value const& value, char const* key) {
    json::Value& member = member_of(value, key);
    if (member.is_array()) return member.as_array();
    REQUIRE(member.is_object());
    json::Array one = json::Array();
    one.push_back(member);
    return one;
}

// the kind of a node, or a marker when the value is not a node
std::string kind_of(json::Value const& value);

// the text of a member of a JSON object (an absent or a non string member fails the REQUIRE)
std::string member_text(json::Value const& value, char const* key) {
    json::Value const* member = value.find(key);
    REQUIRE(member != nullptr);
    if (!member->is_string()) {
        FAIL("member '" << key << "' is not a string (a node? kind=" << kind_of(value) << ")");
        return {};
    }
    return member->as_string();
}

// the `error` flag of the document of a usage tracing tool: it is only there when the file the
// tool read parsed with errors, so an absent member is a REQUIRE and never a read through a null
// pointer (a tool that lost the flag of the file fails here instead of crashing)
bool error_flag(json::Value const& document) {
    json::Value const* flag = document.find("error");
    REQUIRE(flag != nullptr);
    REQUIRE(flag->is_bool());
    return flag->as_bool();
}

// the canonical path of a file: the paths of the answers are the ones the index was given, so a
// comparison against the root a case wrote has to resolve the links of the temporary directory
// first
std::string canonical(std::string const& path) {
    std::error_code error;
    fs::path        target = fs::weakly_canonical(fs::path(path), error);
    return error ? fs::path(path).generic_string() : target.generic_string();
}

// the kind of a node, or a marker when the value is not a node
std::string kind_of(json::Value const& value) {
    if (!value.is_object()) {
        return "<not an object>";
    }
    json::Value const* kind = value.find("kind");
    if (kind == nullptr || !kind->is_string()) {
        return "<not a node>";
    }
    return kind->as_string();
}

// the text of a JSON value that is a string itself (an array of names, a list of codes)
std::string text_of(json::Value const& value) {
    REQUIRE(value.is_string());
    return value.as_string();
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
        REQUIRE(files == std::vector<std::string>{"clean.py", "import.py", "long_line.py",
                                                  "pkg/mod.py", "syntax.py", "trace.py"});
        REQUIRE(files.size() == 6);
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
        // six files of the fixture: clean.py, import.py, long_line.py, pkg/mod.py, syntax.py and
        // trace.py (the module of the usage tracing tools of the `lython_mcp_tools` ctest). It
        // parses, analyses and imports nothing, so it adds no record: the fixture keeps its two
        // errors however many files it holds
        REQUIRE(result.structured.find("files")->as_int() == 6);
        // nothing was skipped: the summary of a complete walk stays the one of the records
        REQUIRE(result.structured.find("skipped")->as_array().empty());
        REQUIRE(member_text(result.structured, "summary") == "2 error(s), 0 warning(s)");

        json::Array const& diagnostics = result.structured.find("diagnostics")->as_array();
        REQUIRE(diagnostics.size() == 2);
        // sorted by file: import.py before syntax.py (clean.py, long_line.py, pkg/mod.py and
        // trace.py have no record)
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
        // the table of the server: the four tools of the workspace (`outline`, `show`,
        // `diagnostics`, `type_of`), the six usage tracing tools and `ast`, every one with its schema
        REQUIRE(tools.size() == 11);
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
        REQUIRE(member_text(tools[10], "name") == "ast");
        for (json::Value const& tool: tools) {
            REQUIRE_FALSE(member_text(tool, "description").empty());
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

        // the usage tracing tools: `file` is required by every one of them, and the ones that ask
        // for a name require it too
        json::Array const& definition_required =
                member_array(*tools[4].find("inputSchema"), "required");
        REQUIRE(definition_required.size() == 1);
        REQUIRE(definition_required[0].as_string() == "file");
        json::Value const& references_schema = *tools[5].find("inputSchema");
        json::Array const& references_required = member_array(references_schema, "required");
        REQUIRE(references_required.size() == 2);
        REQUIRE(references_required[0].as_string() == "file");
        REQUIRE(references_required[1].as_string() == "symbol");
        REQUIRE(member_text(*references_schema.find("properties")->find("kind"), "type") == "string");
        REQUIRE(member_text(*tools[6].find("inputSchema")->find("properties")->find("depth"),
                            "type") == "integer");

        // `ast` reads one file: its only parameter is required
        json::Value const& ast_schema = *tools[10].find("inputSchema");
        REQUIRE(member_text(*ast_schema.find("properties")->find("file"), "type") == "string");
        REQUIRE(member_array(ast_schema, "required").size() == 1);
        REQUIRE(text_of(ast_schema.find("required")->as_array()[0]) == "file");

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

TEST_CASE("MCP_tool_ast") {
    outlog().disable_all();

    // the AST of one file of the workspace as the JSON document of src/ast_json.h: the ids are the
    // ones the parser gave the analysis the workspace keeps, so they are the ones `outline` and
    // `type_of` name
    Workspace workspace(fixture_root());

    SECTION("the document of a file") {
        ToolResult result = tool_ast(workspace, json::parse(R"({"file": "clean.py"})"));

        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "file") == "clean.py");
        REQUIRE(result.structured.find("parsed")->as_bool());
        // the summary counts the nodes of the document, not the nodes of the tree: the GC tree of
        // the module also holds the nodes the analysis made (the type expressions, the temporaries),
        // and the document of `VALUE = 1` holds six -- the module, the expression of the comment of
        // the first line, the comment, the assign, the name it binds and the constant
        REQUIRE(result.summary == "6 node(s)");

        json::Value const& document = *result.structured.find("ast");
        REQUIRE(member_text(document, "kind") == "Module");
        REQUIRE(document.find("id")->as_int() == 1);
        // the module holds the assign of `VALUE = 1`; the fields are the named ones, so `fields`
        // maps a field name to its value
        json::Array& body = member_list(member_of(document, "fields"), "body");
        REQUIRE(body.size() == 2);
        REQUIRE(member_text(body[1], "kind") == "Assign");
        // the assign holds its target and its value, each written as the node itself: a field that
        // holds one node is the node, a field that holds several is an array of them
        json::Object const& assign_fields = member_of(body[1], "fields").as_object();
        json::Array targets = node_list(assign_fields, "targets");
        REQUIRE(targets.size() == 1);
        REQUIRE(member_text(targets[0], "kind") == "Name");
        // the name the assign binds is written with the type sema gave it
        REQUIRE(member_text(targets[0], "type") == "i32");
        json::Array value = node_list(assign_fields, "value");
        REQUIRE(member_text(value[0], "kind") == "Constant");
        // the ids of the document are unique: the module, the comment and its expression, the
        // assign, the name it binds and the constant. The walk goes through the nodes: a field that
        // holds one node is the node, a field that holds several is an array of them, and a field
        // that holds a value that is not a node (a name, a number) has no `kind`
        std::set<int64> ids;
        std::function<void(json::Value const&)> collect = [&](json::Value const& value) {
            if (value.is_object()) {
                if (value.find("kind") != nullptr) {
                    json::Value const* id = value.find("id");
                    REQUIRE(id != nullptr);
                    REQUIRE(id->is_int());
                    ids.insert(id->as_int());
                    json::Object const& fields = member_of(value, "fields").as_object();
                    for (auto const& member: fields) {
                        collect(member.second);
                    }
                    return;
                }
                // not a node: an object of plain values (a range, a position)
                for (auto const& member: value.as_object()) {
                    collect(member.second);
                }
                return;
            }
            if (value.is_array()) {
                for (auto const& item: value.as_array()) {
                    collect(item);
                }
            }
        };
        collect(document);
        REQUIRE(ids.size() == 6);
        // the ids are the ones the parser gave the analysis: the module is the first node
        REQUIRE(member_of(document, "id").as_int() == 1);
    }

    SECTION("a file that did not parse, and a file the workspace refuses") {
        ToolResult broken = tool_ast(workspace, json::parse(R"({"file": "syntax.py"})"));
        REQUIRE(broken.is_error);
        REQUIRE(broken.summary.find("syntax errors") != std::string::npos);

        ToolResult outside = tool_ast(workspace, json::parse(R"({"file": "/etc/passwd"})"));
        REQUIRE(outside.is_error);
        REQUIRE(outside.summary.find("outside the workspace") != std::string::npos);

        ToolResult missing = tool_ast(workspace, json::parse(R"({})"));
        REQUIRE(missing.is_error);
        REQUIRE(missing.summary.find("'file'") != std::string::npos);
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

    SECTION("a file that parsed with errors answers with error: true") {
        // a file of its own: the parser stopped at the `:` of line 2 and kept the statement it had
        // read before it, so the file is indexed and answered. Sema never ran on it, so the type it
        // did not record is "unknown" and the document says the file is partial
        std::string root = scratch_root("lython_mcp_type_of_partial");
        write_file(root + "/partial.py", "x = 1\ndef broken(:\n    pass\n");

        Workspace partial(root);
        ToolResult result = tool_type_of(partial, json::parse(
                                             R"({"file": "partial.py", "line": 1, "col": 0})"));
        REQUIRE_FALSE(result.is_error);
        REQUIRE(member_text(result.structured, "file") == "partial.py");
        REQUIRE(member_text(result.structured, "symbol") == "x");
        REQUIRE(member_text(result.structured, "type") == "unknown");
        REQUIRE(result.structured.find("error")->as_bool());

        // the same file through `find_references`: the index of it is partial too
        ToolResult references = tool_find_references(partial, json::parse(
                                                        R"({"file": "partial.py", "symbol": "x"})"));
        REQUIRE_FALSE(references.is_error);
        REQUIRE(references.structured.find("error")->as_bool());

        fs::remove_all(root);

        // a file that parsed cleanly carries no such flag
        ToolResult clean = tool_type_of(workspace, json::parse(
                                            R"({"file": "pkg/mod.py", "line": 48, "col": 0})"));
        REQUIRE_FALSE(clean.is_error);
        REQUIRE(clean.structured.find("error") == nullptr);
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

TEST_CASE("MCP_usage_tracing_tools") {
    outlog().disable_all();

    // the fixture of tests/mcp/proj/pkg/mod.py: `use` calls `top`, `C.m` is a method of the class
    Workspace workspace(fixture_root());

    // the document of one call, as `tool_call` writes it
    auto query = [&](Workspace& on, std::string const& name, std::string const& arguments) {
        json::Value answer = tool_call(on, json::parse(
                                         R"({"name": ")" + name + R"(", "arguments": )" + arguments + "}"));
        REQUIRE(answer.find("isError")->as_bool() == false);
        return *answer.find("structuredContent");
    };

    SECTION("confined to the root; a file that parsed with errors answers with `error: true`") {
        // a path outside the root is refused by the workspace, as every other tool refuses it
        ToolResult outside = tool_call_paths(workspace, json::parse(
                                                  R"({"file": "/etc/passwd", "from": "a", "to": "b"})"));
        REQUIRE(outside.is_error);
        REQUIRE(outside.summary.find("outside the workspace") != std::string::npos);

        // a file that is not there is a read error, not a protocol error
        ToolResult missing = tool_find_references(workspace,
                                                  json::parse(R"({"file": "nope.py", "symbol": "x"})"));
        REQUIRE(missing.is_error);
        REQUIRE(missing.summary.find("cannot stat") != std::string::npos);

        // a file that parsed with errors is indexed too: the answer is not an isError result, it
        // carries "error": true. The fixture of tests/mcp/proj/syntax.py: the parser stopped at
        // the `:` of line 3, so the module it kept has no body and the symbol table of the index
        // is empty -- the file is answered for, it is not dropped.
        //
        // The flag is the one of the index of the call (`partial`), and every usage tracing tool
        // reads it: the case below asks each of the six tools for a symbol of that file, so a tool
        // that answers without the flag of the file it read fails here.
        std::string const syntax_root = scratch_root("lython_mcp_syntax_error");
        write_file(syntax_root + "/syntax.py",
                   "x = 1\n\n\n"
                   "def broken(:\n"
                   "    pass\n"
                   "\n"
                   "def caller():\n"
                   "    return x\n");

        Workspace partial(syntax_root);
        // the file is indexed, and the answer of the call is not an error result
        std::unique_ptr<tooling::SourceIndex> indexed = partial.index("syntax.py");
        REQUIRE(indexed != nullptr);
        REQUIRE(indexed->entry() != nullptr);
        REQUIRE(indexed->entry()->error);
        // the records of the parser are still in the diagnostics of the index: the file is indexed
        // with its errors, it is not dropped
        REQUIRE(codes_of(indexed->diagnostics()) == std::vector<std::string>{"E-syntax"});

        // every tool answers the file with the flag, and none of them fails on it
        ToolResult references = tool_find_references(partial, json::parse(
                                                        R"({"file": "syntax.py", "symbol": "x"})"));
        REQUIRE_FALSE(references.is_error);
        REQUIRE(error_flag(references.structured));
        REQUIRE(member_array(references.structured, "definitions").size() == 1);

        ToolResult definition = tool_find_definition(partial, json::parse(
                                                         R"({"file": "syntax.py", "symbol": "x"})"));
        REQUIRE_FALSE(definition.is_error);
        REQUIRE(error_flag(definition.structured));

        ToolResult callers = tool_callers(partial, json::parse(
                                               R"({"file": "syntax.py", "function": "caller"})"));
        REQUIRE_FALSE(callers.is_error);
        REQUIRE(error_flag(callers.structured));

        ToolResult callees = tool_callees(partial, json::parse(
                                               R"({"file": "syntax.py", "function": "caller"})"));
        REQUIRE_FALSE(callees.is_error);
        REQUIRE(error_flag(callees.structured));

        ToolResult paths = tool_call_paths(partial, json::parse(
                                                R"({"file": "syntax.py", "from": "caller", "to": "x"})"));
        REQUIRE_FALSE(paths.is_error);
        REQUIRE(error_flag(paths.structured));

        ToolResult unused = tool_unused(partial, json::parse(R"({"file": "syntax.py"})"));
        REQUIRE_FALSE(unused.is_error);
        REQUIRE(error_flag(unused.structured));

        // the same through `tool_call`: the flag is on the structured content of the call
        json::Value called = tool_call(partial, json::parse(
                                              R"({"name": "find_references", "arguments":
                                                 {"file": "syntax.py", "symbol": "x"}})"));
        REQUIRE(called.find("isError")->as_bool() == false);
        REQUIRE(error_flag(*called.find("structuredContent")));

        fs::remove_all(syntax_root);

        // a file that parsed cleanly carries no such flag
        json::Value clean = query(workspace, "find_references", R"({"file": "pkg/mod.py", "symbol": "top"})");
        REQUIRE(clean.find("error") == nullptr);

        // the imports of the index are looked up in the root and nowhere else: the working directory
        // of the process is not an import path, so an import of a file of the root is answered by the
        // module of the root and not by the file of that name the process runs beside. The root of
        // the case holds `escapes.py`, which imports `leak`; the root holds `leak.py` too, and the
        // same module is written one level up, outside the root, with another value: the import must
        // read the one of the root
        std::string const root = scratch_root("lython_mcp_confinement");
        write_file(root + "/escapes.py", "import leak\n\n\ndef use():\n    return leak.value\n");
        write_file(root + "/leak.py", "value = 1\n");
        write_file((fs::path(root) / ".." / "leak.py").generic_string(), "value = 2\n");
        // a file of a subdirectory imports the module that sits beside it
        fs::create_directories(fs::path(root) / "sub");
        write_file(root + "/sub/b.py", "import sibling\n\n\ndef use():\n    return sibling.value\n");
        write_file(root + "/sub/sibling.py", "value = 3\n");

        // the root as the disk sees it: the paths of the answers are the canonical ones
        std::string const base = canonical(root);

        Workspace confined(root);
        std::unique_ptr<tooling::SourceIndex> index = confined.index("escapes.py");
        REQUIRE(index != nullptr);
        // the module of the root is the one the import reads: the definition of the name is the one
        // the root holds, and nothing of the query is left unresolved
        json::Value imported = query(confined, "find_references",
                                     R"({"file": "escapes.py", "symbol": "leak"})");
        json::Array const& definitions = member_array(imported, "definitions");
        REQUIRE(definitions.size() == 1);
        // the file of the definition is the module of the root, exactly: the one written one level
        // up holds the same name, so a test that only looked for "leak.py" would pass on it too
        REQUIRE(member_text(definitions[0], "file") == base + "/leak.py");
        REQUIRE(member_array(imported, "unresolved").empty());
        // and the source the index answers with is the one of the root: the use is on the line the
        // file of the root writes, not on one of the module outside it
        REQUIRE(member_array(imported, "uses").size() >= 1);
        REQUIRE(member_text(member_array(imported, "uses")[0], "line") == "    return leak.value");
        // the modules the index read are the ones of the root: every path is the root or sits under
        // it, and the module of the root is among them
        bool from_root = false;
        for (tooling::ModuleSource* source: index->modules()) {
            std::string const file(source->file.c_str());
            from_root = from_root || file == base + "/leak.py";
            REQUIRE((file == base + "/escapes.py" || file == base + "/leak.py"));
        }
        REQUIRE(from_root);

        // the module a file of a subdirectory imports beside it is found in that subdirectory: the
        // lookup is in the directory of the entry file, not in its parent
        std::unique_ptr<tooling::SourceIndex> nested = confined.index("sub/b.py");
        REQUIRE(nested != nullptr);
        json::Value sibling = query(confined, "find_references",
                                    R"({"file": "sub/b.py", "symbol": "sibling"})");
        // the definition of the import is the module of the subdirectory, exactly: looked up in the
        // parent of the entry directory (what the index used to do) it would be the file one level
        // up, and looked up nowhere it would not be there at all
        for (json::Value const& definition: member_array(sibling, "definitions")) {
            REQUIRE(member_text(definition, "file") == base + "/sub/sibling.py");
        }
        bool sibling_read = false;
        for (tooling::ModuleSource* source: nested->modules()) {
            std::string const file(source->file.c_str());
            REQUIRE((file == base + "/sub/b.py" || file == base + "/sub/sibling.py"));
            sibling_read = sibling_read || std::string(source->file.c_str()) == base + "/sub/sibling.py";
        }
        REQUIRE(sibling_read);

        // a symbolic link inside the root that points out of it is refused, and no import reads the
        // file it points to: the index is built out of the confined path, the same one the analysis
        // read
        fs::path out_link = fs::temp_directory_path() / "lython_mcp_linked_out.py";
        fs::remove(out_link);
        write_file(out_link.generic_string(), "secret_link = 1\n");
        fs::remove(fs::path(root) / "linked.py");
        fs::create_symlink(out_link, fs::path(root) / "linked.py");

        ToolResult linked = tool_outline(confined, json::parse(R"({"file": "linked.py"})"));
        REQUIRE(linked.is_error);
        REQUIRE(linked.summary.find("outside the workspace") != std::string::npos);

        // the import of the link is a module that is not found: the link leads out of the root, so
        // neither the index of the usage tracing tools nor the analysis of the cache reads the file
        // it points to, and nothing of its content is answered
        write_file(out_link.generic_string(), "def secret_link(token: int) -> int:\n    return token\n");
        write_file(root + "/through.py",
                   "import linked\n\n\ndef use():\n    return linked.secret_link(1)\n");

        ToolResult import_link = tool_find_references(confined, json::parse(
                                                          R"({"file": "through.py", "symbol": "linked"})"));
        REQUIRE_FALSE(import_link.is_error);
        // the name of the outside definition is answered nowhere in the document of the query
        REQUIRE(json::dump(import_link.structured).find("secret_link") == std::string::npos);
        for (json::Value const& definition: member_array(import_link.structured, "definitions")) {
            std::string const file = member_text(definition, "file");
            REQUIRE((file == base + "/through.py" || file == base + "/linked.py"));
        }

        ToolResult definition_link = tool_find_definition(confined, json::parse(
                                                              R"({"file": "through.py", "symbol": "linked"})"));
        REQUIRE_FALSE(definition_link.is_error);
        REQUIRE(json::dump(definition_link.structured).find("secret_link") == std::string::npos);

        // `callees` of `use`: the call it makes is one the index could not resolve -- the module of
        // the link is not there, so the index has no definition to point at. The signature of the
        // definition the link points to is answered nowhere, and the notes of the answer say that
        // the module was not found
        ToolResult callees_link = tool_callees(confined, json::parse(
                                                   R"({"file": "through.py", "function": "use"})"));
        REQUIRE_FALSE(callees_link.is_error);
        REQUIRE(json::dump(callees_link.structured).find("secret_link(token: int) -> int") ==
                std::string::npos);
        bool note = false;
        for (json::Value const& entry: member_array(callees_link.structured, "unresolved")) {
            REQUIRE(entry.is_string());
            note = note || std::string(entry.as_string().c_str()).find("`linked` was not found") !=
                               std::string::npos;
        }
        REQUIRE_FALSE(json::dump(callees_link.structured).empty());
        REQUIRE(note);

        // the index read the file of the root and nothing else: the link is not a module of it
        std::unique_ptr<tooling::SourceIndex> through = confined.index("through.py");
        REQUIRE(through != nullptr);
        for (tooling::ModuleSource* source: through->modules()) {
            REQUIRE(std::string(source->file.c_str()) == base + "/through.py");
        }
        // and the module is not in its symbol table either: the definition of the name is the
        // import statement of the file of the root, never a definition of the module outside it
        std::string const link_target = canonical((fs::temp_directory_path() /
                                                   "lython_mcp_linked_out.py")
                                                      .generic_string());
        for (auto const& entry: through->symbols()) {
            REQUIRE(std::string(entry.second.file.c_str()) != link_target);
        }

        // and the analysis of the cache reports the import as not found: sema did not read the link
        // either (a module it read would have typed `linked` as a module and left no record)
        FileAnalysis const& linked_analysis = confined.file("through.py");
        REQUIRE(linked_analysis.ok());
        REQUIRE(codes_of(linked_analysis.diagnostics) ==
                std::vector<std::string>{"E-import-module-not-found"});

        // the same through a symlinked directory: the package of the root is a link to a directory
        // outside it, and `lnkdir.secret_dir` is not answered
        fs::path out_dir = fs::temp_directory_path() / "lython_mcp_outside_dir";
        fs::remove_all(out_dir);
        fs::create_directories(out_dir);
        write_file((out_dir / "__init__.py").generic_string(), "def secret_dir() -> int:\n    return 1\n");
        fs::remove_all(fs::path(root) / "lnkdir");
        fs::create_symlink(out_dir, fs::path(root) / "lnkdir");
        write_file(root + "/via_dir.py", "import lnkdir\n\n\ndef use():\n    return lnkdir.secret_dir()\n");

        // the qualified name of a module outside the root is not in the symbol table of the index
        // either: the suffix match of `find_definition` answers the name `secret_dir` of the file
        // of the root only, never the definition of the module the link points to
        ToolResult dir_definition = tool_find_definition(confined, json::parse(
                                                             R"({"file": "via_dir.py", "symbol": "lnkdir.secret_dir"})"));
        REQUIRE_FALSE(dir_definition.is_error);
        for (json::Value const& entry: member_array(dir_definition.structured, "definitions")) {
            REQUIRE(member_text(entry, "file").find("lython_mcp_outside_dir") == std::string::npos);
        }

        std::unique_ptr<tooling::SourceIndex> via_dir = confined.index("via_dir.py");
        REQUIRE(via_dir != nullptr);
        for (tooling::ModuleSource* source: via_dir->modules()) {
            REQUIRE(std::string(source->file.c_str()) == base + "/via_dir.py");
        }
        FileAnalysis const& dir_analysis = confined.file("via_dir.py");
        REQUIRE(dir_analysis.ok());
        REQUIRE(codes_of(dir_analysis.diagnostics) ==
                std::vector<std::string>{"E-import-module-not-found"});

        fs::remove(fs::path(root) / "lnkdir");
        fs::remove_all(out_dir);
        fs::remove(fs::path(root) / "linked.py");
        fs::remove(out_link);

        fs::remove_all(root);
        fs::remove(fs::path(root) / ".." / "leak.py");
    }

    SECTION("the working directory of the process is not an import path") {
        // the leak this section pins: `ImportLib::lookup_module` searches the working directory
        // first (python's own rule, `ImportLib::search_cwd`), and the analyses of the workspace go
        // through that library. The server turns the search off in its constructor, so a module of
        // the directory the process happens to run in is never answered for a file of the root
        std::string root = scratch_root("lython_mcp_cwd");
        std::string cwd  = scratch_root("lython_mcp_cwd_proc");
        write_file(root + "/escapes.py", "import leak\n\n\ndef use():\n    return leak.value\n");
        write_file(root + "/leak.py", "value = 1\n");
        write_file(cwd + "/leak.py", "value = 2\n");

        // the process runs beside the module the root does not hold
        fs::current_path(cwd);
        Workspace confined(root);
        std::unique_ptr<tooling::SourceIndex> index = confined.index("escapes.py");
        REQUIRE(index != nullptr);
        std::string const base = canonical(root);
        bool           from_root = false;
        for (tooling::ModuleSource* source: index->modules()) {
            std::string const file(source->file.c_str());
            from_root = from_root || file == base + "/leak.py";
            REQUIRE((file == base + "/escapes.py" || file == base + "/leak.py"));
        }
        REQUIRE(from_root);

        json::Value imported = query(confined, "find_references",
                                     R"({"file": "escapes.py", "symbol": "leak"})");
        json::Array const& definitions = member_array(imported, "definitions");
        REQUIRE(definitions.size() == 1);
        REQUIRE(member_text(definitions[0], "file") == base + "/leak.py");
        REQUIRE(member_array(imported, "unresolved").empty());
        REQUIRE(member_array(imported, "uses").size() >= 1);
        REQUIRE(member_text(member_array(imported, "uses")[0], "line") == "    return leak.value");

        fs::current_path(fs::temp_directory_path());
        fs::remove_all(root);
        fs::remove_all(cwd);
    }

    SECTION("a root reached through a link is looked up under its target") {
        // the root of the case is a symbolic link to a directory beside it: the paths of the
        // answers are the canonical ones, so an import of a file of the root is answered by the
        // module of the target and not by the file of the link
        std::string const real = scratch_root("lython_mcp_link_root");
        std::string const link = scratch_root("lython_mcp_link_name");
        write_file(real + "/escapes.py", "import leak\n\n\ndef use():\n    return leak.value\n");
        write_file(real + "/leak.py", "value = 1\n");
        fs::create_symlink(fs::path(real), fs::path(link) / "inner");

        Workspace confined(link + "/inner");
        std::unique_ptr<tooling::SourceIndex> index = confined.index("escapes.py");
        REQUIRE(index != nullptr);
        std::string const base = canonical(real);
        bool           from_root = false;
        for (tooling::ModuleSource* source: index->modules()) {
            std::string const file(source->file.c_str());
            from_root = from_root || file == base + "/leak.py";
            REQUIRE((file == base + "/escapes.py" || file == base + "/leak.py"));
        }
        REQUIRE(from_root);

        json::Value imported = query(confined, "find_references",
                                     R"({"file": "escapes.py", "symbol": "leak"})");
        REQUIRE(member_array(imported, "definitions").size() >= 1);
        REQUIRE(member_text(member_array(imported, "definitions")[0], "file") == base + "/leak.py");
        REQUIRE(member_array(imported, "unresolved").empty());

        fs::remove_all(real);
        fs::remove_all(link);
    }

    SECTION("the working directory of the process is not an import path of the cache either") {
        // the same leak through the analysis cache: `Workspace::file` reads a file through
        // `ImportLib`, whose `lookup_module` searches the working directory first. The server turns
        // that search off once, in the constructor of the workspace, so a module of the directory
        // the process runs in is not answered for a file of the root
        std::string root = scratch_root("lython_mcp_cache_cwd");
        std::string cwd  = scratch_root("lython_mcp_cache_cwd_proc");
        write_file(root + "/uses.py", "import leak\n\n\ndef use():\n    return leak.value\n");
        write_file(root + "/leak.py", "value = 1\n");
        write_file(cwd + "/leak.py", "value = 2\n");

        fs::current_path(cwd);
        Workspace confined(root);
        FileAnalysis const& analysis = confined.file("uses.py");
        REQUIRE(analysis.ok());
        REQUIRE(analysis.parsed);
        // the analysis is the one of the file of the root, and sema resolved its import: the
        // module the analyser read is the one of the root, not the one of the working directory
        std::unique_ptr<tooling::SourceIndex> index = confined.index("uses.py");
        REQUIRE(index != nullptr);
        std::string const base = canonical(root);
        bool           from_root = false;
        for (tooling::ModuleSource* source: index->modules()) {
            std::string const file(source->file.c_str());
            from_root = from_root || file == base + "/leak.py";
            REQUIRE((file == base + "/uses.py" || file == base + "/leak.py"));
        }
        REQUIRE(from_root);

        json::Value imported = query(confined, "find_references",
                                     R"({"file": "uses.py", "symbol": "leak"})");
        REQUIRE(member_array(imported, "definitions").size() >= 1);
        REQUIRE(member_text(member_array(imported, "definitions")[0], "file") == base + "/leak.py");
        REQUIRE(member_array(imported, "unresolved").empty());
        REQUIRE(member_array(imported, "uses").size() >= 1);
        REQUIRE(member_text(member_array(imported, "uses")[0], "line") == "    return leak.value");

        // the same leak the reviewer reproduced through the analysis of the cache, with the module
        // of the working directory holding a name the root does not: the analysis of the file of the
        // root is answered by the module of the root -- the import of it is not a record, and the
        // name it binds is the module of the root, not the one of unknown content the module of the
        // working directory would have left
        write_file(cwd + "/leak.py", "value = 2\nnope = 1\n");
        write_file(root + "/other.py",
                   "import leak\n\n\ndef use():\n    return leak.value\n\n\ndef g():\n    return leak\n");
        FileAnalysis const& cache = confined.file("other.py");
        REQUIRE(cache.ok());
        REQUIRE(cache.parsed);
        REQUIRE(codes_of(cache.diagnostics).empty());
        ToolResult type_of_module = tool_type_of(
                confined, json::parse(R"({"file": "other.py", "line": 5, "col": 11})"));
        REQUIRE_FALSE(type_of_module.is_error);
        REQUIRE(member_text(type_of_module.structured, "type") == "Module");

        fs::current_path(fs::temp_directory_path());
        fs::remove_all(root);
        fs::remove_all(cwd);
    }

    SECTION("an extra import path outside the root is read, and nothing else is") {
        // the server gives the modules of `--path` to the imports beside the root: a module of that
        // directory is read by the analysis of the cache and by the index of the tools, while a
        // module of a directory that is neither the root nor a `--path` is not. The confinement is
        // to ANY of the given directories (`ImportLib::allows_file`, `confined_file`), not to every
        // one of them: a rule that required all of them would refuse every module of a `--path`
        // directory outside the root
        std::string const root = scratch_root("lython_mcp_extra_path_root");
        std::string const extra = scratch_root("lython_mcp_extra_path_dir");
        std::string const other = scratch_root("lython_mcp_extra_path_other");
        write_file(root + "/b.py", "import helper\n\n\ndef use():\n    return helper.helper_fn()\n");
        write_file(extra + "/helper.py", "def helper_fn() -> int:\n    return 1\n");
        write_file(other + "/stray.py", "def stray_fn() -> int:\n    return 9\n");
        std::string const base = canonical(root);
        std::string const helper_file = canonical(extra + "/helper.py");

        // the paths and the roots of the cache of the process before this case: the extra import
        // paths are given to that singleton, and the case after this one must not be confined to
        // them (the constructor of a workspace drops the confined directories of the ones before
        // it, it does not drop the paths)
        std::vector<std::string> paths_before;
        std::vector<std::string> roots_before;
        for (String const& path: ImportLib::instance()->paths()) {
            paths_before.push_back(std::string(path.c_str()));
        }
        for (std::string const& held: ImportLib::instance()->confined_roots()) {
            roots_before.push_back(held);
        }

        Workspace confined(root);
        confined.add_import_path(extra);

        // the analysis of the cache: sema read the module of the extra path, so the import is not a
        // record and the name it binds is a module
        FileAnalysis const& analysis = confined.file("b.py");
        REQUIRE(analysis.ok());
        REQUIRE(analysis.parsed);
        REQUIRE(codes_of(analysis.diagnostics).empty());
        ToolResult typed = tool_type_of(confined, json::parse(R"({"file": "b.py", "line": 5, "col": 11})"));
        REQUIRE_FALSE(typed.is_error);
        REQUIRE(member_text(typed.structured, "type") == "Module");

        // and the index of the tools reads the same file: the definition of the call is the one the
        // extra path holds, with its signature and its range
        json::Value callees = query(confined, "callees", R"({"file": "b.py", "function": "use"})");
        json::Array const& answered = member_array(callees, "callees");
        REQUIRE(answered.size() == 1);
        REQUIRE(member_text(answered[0], "name") == "helper_fn");
        REQUIRE(member_text(answered[0], "signature") == "def helper_fn() -> int");
        REQUIRE(member_text(answered[0], "file") == helper_file);
        REQUIRE(member_array(callees, "unresolved").empty());

        std::unique_ptr<tooling::SourceIndex> index = confined.index("b.py");
        REQUIRE(index != nullptr);
        bool from_extra = false;
        for (tooling::ModuleSource* source: index->modules()) {
            std::string const file(source->file.c_str());
            REQUIRE((file == base + "/b.py" || file == helper_file));
            from_extra = from_extra || file == helper_file;
        }
        REQUIRE(from_extra);

        // a module of a directory that is neither the root nor a `--path` is not read: the import
        // of it is a module the server did not find, as one that is not there at all
        write_file(root + "/c.py", "import stray\n\n\ndef use():\n    return stray.stray_fn()\n");
        FileAnalysis const& refused = confined.file("c.py");
        REQUIRE(refused.ok());
        REQUIRE(codes_of(refused.diagnostics) == std::vector<std::string>{"E-import-module-not-found"});
        ToolResult stray = tool_callees(confined, json::parse(R"({"file": "c.py", "function": "use"})"));
        REQUIRE_FALSE(stray.is_error);
        REQUIRE(member_array(stray.structured, "callees").empty());

        // the paths and the roots of the cache are handed back before this case ends
        ImportLib& cache = *ImportLib::instance();
        cache.confined_to = Array<std::string>();
        for (std::string const& kept: roots_before) {
            cache.confined_to.push_back(kept);
        }
        Array<String> given = cache.paths();
        for (std::size_t count = given.size(); count > paths_before.size(); --count) {
            cache.remove_path(given[count - 1]);
        }

        fs::remove_all(root);
        fs::remove_all(extra);
        fs::remove_all(other);
    }

    SECTION("the source line of a use is bounded to 200 code points") {
        // the fixture of tests/mcp/proj/long_line.py: one line of 311 code points -- the 15 of the
        // call and of the comment it opens in ASCII, the 296 after it two bytes each (607 bytes in
        // all). The bound counts code points and cuts on a code point boundary, so the answer holds
        // 200 code points and "...": 203 UTF-8 code points and 388 bytes, not the 203 bytes a bound
        // that counted bytes would have answered (200 + 3), which would leave the sequence the cut
        // lands in half read. The file parses cleanly and imports nothing, so the fixture keeps its
        // "2 error(s), 0 warning(s)" however many files it holds
        json::Value answer = query(workspace, "find_references",
                                   R"({"file": "long_line.py", "symbol": "wide"})");
        json::Array const& uses = member_array(answer, "uses");
        REQUIRE(uses.size() == 1);
        // the file parses cleanly: the answer carries no `error` flag
        REQUIRE(answer.find("error") == nullptr);
        std::string const line = member_text(uses[0], "line");
        REQUIRE(code_point_length(line) == 203);
        REQUIRE(line.compare(0, 11, "    wide(1)") == 0);
        // the answer holds the 200 code points of the line and the three bytes of "...": the first
        // 15 code points are the ASCII of the call and of the comment it opens, the next 185 are
        // two bytes each (370 bytes), then the three bytes of "..." -- 388 bytes in all, one byte
        // more than a bound that counted bytes would have answered (200 + 3)
        REQUIRE(line.size() == 15 + 185 * 2 + 3);
        REQUIRE(line.compare(line.size() - 3, 3, "...") == 0);
        // the cut landed on a code point boundary: the 200 code points before the "..." are whole
        // code points (a cut inside a sequence would make `code_point_length` count the continuation
        // bytes), and no sequence of the answer is left half read
        REQUIRE(code_point_length(line.substr(0, line.size() - 3)) == 200);
        // and the answer is the bound of the fixture itself, read back out of the file: the same
        // three numbers as above, measured instead of written, so the fixture and the assertion
        // cannot drift apart
        std::ifstream fixture(fs::path(LY_MCP_FIXTURE) / "proj" / "long_line.py",
                              std::ios::binary);
        REQUIRE(fixture.good());
        std::string const source = std::string(std::istreambuf_iterator<char>(fixture),
                                               std::istreambuf_iterator<char>());
        std::string const longest = longest_line(source);
        REQUIRE(code_point_length(longest) == 311);
        REQUIRE(longest.size() == 607);
        REQUIRE(line == bounded_of(longest, 200));
        // the line the index answers with is the source line itself: the bound is the only thing
        // between it and the answer, so a line that is already short is answered verbatim
        json::Value short_line = query(workspace, "find_references",
                                       R"({"file": "pkg/mod.py", "symbol": "top"})");
        REQUIRE(member_text(member_array(short_line, "uses")[0], "line") == "    top(v)");
    }

    SECTION("the queries answer what the index holds") {
        json::Value definitions = query(workspace, "find_definition", R"({"file": "pkg/mod.py", "symbol": "C.m"})");
        REQUIRE(member_text(member_array(definitions, "definitions")[0], "qualified_name") == "C.m");

        json::Value references = query(workspace, "find_references", R"({"file": "pkg/mod.py", "symbol": "top"})");
        REQUIRE(member_array(references, "definitions").size() == 1);
        REQUIRE(member_array(references, "uses").size() == 1);
        REQUIRE(member_text(member_array(references, "uses")[0], "kind") == "call");
        REQUIRE(member_text(member_array(references, "uses")[0], "line") == "    top(v)");

        json::Value callers = query(workspace, "callers", R"({"file": "pkg/mod.py", "function": "top"})");
        REQUIRE(member_array(callers, "callers").size() == 1);
        REQUIRE(member_text(member_array(callers, "callers")[0], "name") == "use");

        json::Value callees = query(workspace, "callees", R"({"file": "pkg/mod.py", "function": "use"})");
        REQUIRE(member_array(callees, "callees").size() == 1);
        REQUIRE(member_text(member_array(callees, "callees")[0], "name") == "top");

        json::Value paths = query(workspace, "call_paths",
                                  R"({"file": "pkg/mod.py", "from": "<module>", "to": "top"})");
        REQUIRE(member_array(paths, "paths").empty());

        json::Value unused = query(workspace, "unused", R"({"file": "pkg/mod.py"})");
        REQUIRE_FALSE(member_array(unused, "functions").empty());
    }

    SECTION("`truncated` says whether the answer stopped before it had read every entry") {
        // a root of its own: seven functions, one of them called twice, none of them unused
        std::string root = scratch_root("lython_mcp_truncated");
        std::string text;
        for (int i = 1; i <= 7; ++i) {
            text += "def f" + std::to_string(i) + "():\n    return " + std::to_string(i) + "\n\n";
        }
        text += "def caller():\n    f1()\n    f1()\n    return 0\n";
        write_file(root + "/many.py", text);

        Workspace many(root);
        json::Value every = query(many, "unused", R"({"file": "many.py"})");
        std::size_t const total = every.find("total")->as_int();
        REQUIRE(total == 7);  // the seven functions and `caller`: the import of the file is not
                             // reported unused
        REQUIRE_FALSE(every.find("truncated")->as_bool());
        REQUIRE(member_array(every, "functions").size() == 7);

        // one entry less than the answer holds: the query stopped before it had read them all
        ToolResult cut_result = tool_unused(many, json::parse(
            R"({"file": "many.py", "max_results": 6})"));
        REQUIRE_FALSE(cut_result.is_error);
        json::Value const& cut = cut_result.structured;
        REQUIRE(cut.find("truncated")->as_bool());
        REQUIRE(member_array(cut, "functions").size() == 6);
        REQUIRE(cut.find("total")->as_int() == total);
        REQUIRE(cut.find("max_results")->as_int() == 6);
        // and the summary of the call says so too
        REQUIRE(cut_result.summary.find("(truncated)") != std::string::npos);
        REQUIRE(cut_result.summary.find("6 entries") != std::string::npos);

        // the same limit on a query that holds fewer entries: nothing was cut
        json::Value whole = query(many, "callers", R"({"file": "many.py", "function": "f1"})");
        REQUIRE(member_array(whole, "callers").size() == 1);
        REQUIRE_FALSE(whole.find("truncated")->as_bool());

        fs::remove_all(root);
    }

    SECTION("`find_references` is not truncated when every use fits in the answer") {
        // a root of its own: a module the entry imports and one use of a name of it
        std::string root = scratch_root("lython_mcp_find_references");
        write_file(root + "/extmod.py", "def used():\n    return 1\n");
        write_file(root + "/c.py", "import extmod\n\n\nextmod.used()\n");

        Workspace local(root);
        // one use, asked for fifty: the answer holds it and says it is not truncated
        json::Value const& answer = query(local, "find_references",
                                          R"({"file": "c.py", "symbol": "extmod", "max_results": 50})");
        REQUIRE(member_array(answer, "uses").size() == 1);
        REQUIRE(answer.find("total")->as_int() == 1);
        REQUIRE(answer.find("max_results")->as_int() == 50);
        REQUIRE_FALSE(answer.find("truncated")->as_bool());

        // one use, asked for one: still nothing was cut
        ToolResult whole = tool_find_references(local, json::parse(
            R"({"file": "c.py", "symbol": "extmod", "max_results": 1})"));
        REQUIRE_FALSE(whole.is_error);
        REQUIRE_FALSE(whole.structured.find("truncated")->as_bool());
        REQUIRE(whole.summary.find("(truncated)") == std::string::npos);

        // a name the entry module and the imported one both define, asked for one of the two
        write_file(root + "/extmod.py", "def used():\n    return 1\n\n\ndef used_again():\n    return 2\n");
        write_file(root + "/c.py",
                   "import extmod\n\n\ndef used_again():\n    return extmod.used()\n");
        Workspace two(root);
        json::Value both = query(two, "find_definition",
                                 R"({"file": "c.py", "symbol": "used_again"})");
        REQUIRE(member_array(both, "definitions").size() == 2);
        REQUIRE(both.find("total")->as_int() == 2);
        REQUIRE_FALSE(both.find("truncated")->as_bool());

        ToolResult one = tool_find_definition(two, json::parse(
            R"({"file": "c.py", "symbol": "used_again", "max_results": 1})"));
        REQUIRE_FALSE(one.is_error);
        REQUIRE(member_array(one.structured, "definitions").size() == 1);
        REQUIRE(one.structured.find("total")->as_int() == 2);
        REQUIRE(one.structured.find("truncated")->as_bool());
        REQUIRE(one.summary.find("(truncated)") != std::string::npos);

        fs::remove_all(root);
    }

    SECTION("the parameters") {
        ToolResult none = tool_find_references(workspace, json::parse(R"({"file": "pkg/mod.py"})"));
        REQUIRE(none.is_error);
        REQUIRE(none.summary == "parameter 'symbol' is required");

        ToolResult no_file = tool_unused(workspace, json::parse(R"({})"));
        REQUIRE(no_file.is_error);
        REQUIRE(no_file.summary == "parameter 'file' is required");

        ToolResult depth = tool_callers(workspace, json::parse(
                                               R"({"file": "pkg/mod.py", "function": "top", "depth": 9})"));
        REQUIRE(depth.is_error);
        REQUIRE(depth.summary.find("parameter 'depth' must be between 1 and 5") != std::string::npos);

        ToolResult many = tool_unused(workspace, json::parse(
                                             R"({"file": "pkg/mod.py", "max_results": 900})"));
        REQUIRE(many.is_error);
        REQUIRE(many.summary.find("parameter 'max_results' must be between 1 and 500") !=
                std::string::npos);

        ToolResult number = tool_find_definition(workspace,
                                                 json::parse(R"({"file": "pkg/mod.py", "line": "x"})"));
        REQUIRE(number.is_error);
        REQUIRE(number.summary == "parameter 'line' must be an integer");

        // an unknown tool is an isError result, not a protocol error
        json::Value unknown = tool_call(workspace, json::parse(R"({"name": "nope"})"));
        REQUIRE(unknown.find("isError")->as_bool());
    }
}
