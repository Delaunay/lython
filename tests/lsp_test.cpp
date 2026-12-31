// The language server protocol of `lython lsp`: the positions (LSP counts lines from 0 and
// columns in UTF-16 code units, lython counts lines from 1 and columns in bytes), the documents
// the server holds and `textDocument/hover`.

#include <catch2/catch_all.hpp>

#include "lsp/lsp.h"

#include "utilities/names.h"
#include "utilities/strings.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace lython;

namespace {

// the uri of the document of the tests
std::string const URI = "file:///lsp_test.py";

// the value of the contents of a hover result, "" when there is none
std::string hover_text(jsonrpc::Value const& result);

// the value of the hover of `line:character`, "" when there is none
std::string hover_value(DocumentStore& store, int line, int character) {
    jsonrpc::Object params;
    params.emplace_back("textDocument", jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(URI)}}));
    jsonrpc::Object position_object;
    position_object.emplace_back("line", jsonrpc::Value(line));
    position_object.emplace_back("character", jsonrpc::Value(character));
    params.emplace_back("position", jsonrpc::Value(std::move(position_object)));

    return hover_text(hover(store, jsonrpc::Value(std::move(params))));
}

// the value of the contents of a hover result, "" when there is none
std::string hover_text(jsonrpc::Value const& result) {
    if (result.is_null()) {
        return std::string();
    }
    jsonrpc::Value const* contents = result.find("contents");
    if (contents == nullptr || !contents->is_object()) {
        return std::string();
    }
    jsonrpc::Value const* value = contents->find("value");
    return value != nullptr && value->is_string() ? value->as_string() : std::string();
}

// the range of the hover of `line:character`, as {"line": n, "character": m} for both ends
std::string hover_range(DocumentStore& store, int line, int character) {
    jsonrpc::Object params;
    params.emplace_back("textDocument", jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(URI)}}));
    jsonrpc::Object position_object;
    position_object.emplace_back("line", jsonrpc::Value(line));
    position_object.emplace_back("character", jsonrpc::Value(character));
    params.emplace_back("position", jsonrpc::Value(std::move(position_object)));

    jsonrpc::Value result = hover(store, jsonrpc::Value(std::move(params)));
    if (result.is_null()) {
        return std::string();
    }
    jsonrpc::Value const* range = result.find("range");
    if (range == nullptr || !range->is_object()) {
        return std::string();
    }
    jsonrpc::Value const* start = range->find("start");
    jsonrpc::Value const* end   = range->find("end");
    if (start == nullptr || end == nullptr) {
        return std::string();
    }
    std::string out;
    out += std::to_string(start->find("line")->as_int());
    out += ":";
    out += std::to_string(start->find("character")->as_int());
    out += "-";
    out += std::to_string(end->find("line")->as_int());
    out += ":";
    out += std::to_string(end->find("character")->as_int());
    return out;
}

}  // namespace

TEST_CASE("LSP_Positions") {
    // lython counts lines from 1 and columns in bytes, LSP counts lines from 0 and columns in
    // UTF-16 code units
    std::string text = "abc\n";

    LspPosition position;
    REQUIRE(lsp_position({1, 0}, text, position));
    REQUIRE(position.line == 0);
    REQUIRE(position.character == 0);

    REQUIRE(lsp_position({1, 3}, text, position));
    REQUIRE(position.line == 0);
    REQUIRE(position.character == 3);

    REQUIRE(lsp_position({2, 0}, text, position));
    REQUIRE(position.line == 1);
    REQUIRE(position.character == 0);

    // a line that does not exist
    REQUIRE_FALSE(lsp_position({3, 0}, text, position));
    // a line below 1
    REQUIRE_FALSE(lsp_position({0, 0}, text, position));

    // the other way round
    LythonPosition location;
    REQUIRE(lython_position({0, 0}, text, location));
    REQUIRE(location.line == 1);
    REQUIRE(location.col == 0);

    REQUIRE(lython_position({1, 0}, text, location));
    REQUIRE(location.line == 2);
    REQUIRE(location.col == 0);

    // a position outside the document
    REQUIRE_FALSE(lython_position({2, 0}, text, location));
    REQUIRE_FALSE(lython_position({-1, 0}, text, location));
}

TEST_CASE("LSP_Positions_Unicode") {
    // a column is a UTF-16 code unit, not a byte: a 3 byte character is one code unit, a
    // character outside the BMP (a surrogate pair) is two
    std::string text = "\xc3\xa9x\n";  // "éx\n"

    LspPosition position;
    REQUIRE(lsp_position({1, 0}, text, position));
    REQUIRE(position.character == 0);
    // the byte 2 is after the 2 bytes of "é": one code unit
    REQUIRE(lsp_position({1, 2}, text, position));
    REQUIRE(position.character == 1);
    REQUIRE(lsp_position({1, 3}, text, position));
    REQUIRE(position.character == 2);

    LythonPosition location;
    REQUIRE(lython_position({0, 1}, text, location));
    REQUIRE(location.line == 1);
    REQUIRE(location.col == 2);

    // an emoji: two UTF-16 code units (a surrogate pair), four bytes
    std::string emoji = "\xf0\x9f\x98\x80y\n";
    REQUIRE(lsp_position({1, 4}, emoji, position));
    REQUIRE(position.character == 2);
    REQUIRE(lsp_position({1, 5}, emoji, position));
    REQUIRE(position.character == 3);
    // the other way round: the code unit 1 is inside the pair, the code unit 2 is after it
    REQUIRE(lython_position({0, 1}, emoji, location));
    REQUIRE(location.col == 4);
    REQUIRE(lython_position({0, 2}, emoji, location));
    REQUIRE(location.col == 4);
    REQUIRE(lython_position({0, 3}, emoji, location));
    REQUIRE(location.col == 5);

    // a character of three bytes is one code unit too (a CJK character, U+4E2D)
    std::string cjk = "\xe4\xb8\xad\n";
    REQUIRE(lsp_position({1, 3}, cjk, position));
    REQUIRE(position.character == 1);
    REQUIRE(lython_position({0, 1}, cjk, location));
    REQUIRE(location.col == 3);
}

TEST_CASE("LSP_Positions_Line_End") {
    // a column past the end of a line is the end of that line: it does not spill onto the next
    // ones
    std::string text = "ab\ncd\n";

    LspPosition position;
    REQUIRE(lsp_position({1, 50}, text, position));
    REQUIRE(position.line == 0);
    REQUIRE(position.character == 2);
    // the last line, past its end: the end of the document
    REQUIRE(lsp_position({2, 50}, text, position));
    REQUIRE(position.line == 1);
    REQUIRE(position.character == 2);

    LythonPosition location;
    REQUIRE(lython_position({0, 50}, text, location));
    REQUIRE(location.line == 1);
    REQUIRE(location.col == 2);
    REQUIRE(lython_position({1, 50}, text, location));
    REQUIRE(location.line == 2);
    REQUIRE(location.col == 2);
}

TEST_CASE("LSP_Ranges") {
    std::string text = "abc\ndef\n";

    LspRange range;
    // a range of one node of the first line
    DiagnosticRange range_of_one;
    range_of_one.lineno     = 1;
    range_of_one.col_offset = 0;
    range_of_one.end_lineno = 1;
    range_of_one.end_col_offset = 3;
    REQUIRE(lsp_range(range_of_one, text, range));
    REQUIRE(range.start.line == 0);
    REQUIRE(range.start.character == 0);
    REQUIRE(range.end.line == 0);
    REQUIRE(range.end.character == 3);

    // an unknown end is the start (an empty range)
    DiagnosticRange open = DiagnosticRange::of(1, 1, 1);
    open.end_lineno      = DIAGNOSTIC_UNKNOWN;
    REQUIRE(lsp_range(open, text, range));
    REQUIRE(range.end.line == range.start.line);
    REQUIRE(range.end.character == range.start.character);

    // an unknown range
    REQUIRE_FALSE(lsp_range(DiagnosticRange(), text, range));

    jsonrpc::Value json = range_json(range_of_one, text);
    REQUIRE(json.is_object());
    REQUIRE(json.find("start")->find("line")->as_int() == 0);
    REQUIRE(json.find("end")->find("character")->as_int() == 3);
}

TEST_CASE("LSP_Document_Store") {
    DocumentStore store;

    std::string text = "x: int = 1\n";
    store.open(String(URI.c_str()), text, 1);

    REQUIRE(store.is_open(String(URI.c_str())));
    REQUIRE(store.document(String(URI.c_str())) != nullptr);
    REQUIRE(store.text(String(URI.c_str())) == text);

    // a document that was never opened
    REQUIRE_FALSE(store.is_open(String("file:///nope.py")));
    REQUIRE(store.document(String("file:///nope.py")) == nullptr);

    // a change re-analyses the document
    store.open(String(URI.c_str()), "x: int = 2\n", 2);
    REQUIRE(store.document(String(URI.c_str())) != nullptr);

    // a closed document is gone
    store.close(String(URI.c_str()));
    REQUIRE_FALSE(store.is_open(String(URI.c_str())));
    REQUIRE(store.document(String(URI.c_str())) == nullptr);
}

// the range of an LSP Diagnostic, as "line:character-line:character"
static std::string diagnostic_range(jsonrpc::Value const& diagnostic) {
    jsonrpc::Value const* range = diagnostic.find("range");
    REQUIRE(range != nullptr);
    REQUIRE(range->is_object());
    jsonrpc::Value const* start = range->find("start");
    jsonrpc::Value const* end   = range->find("end");
    REQUIRE(start != nullptr);
    REQUIRE(end != nullptr);
    return std::to_string(start->find("line")->as_int()) + ":" +
           std::to_string(start->find("character")->as_int()) + "-" +
           std::to_string(end->find("line")->as_int()) + ":" +
           std::to_string(end->find("character")->as_int());
}

TEST_CASE("LSP_Publish_Diagnostics") {
    DocumentStore store;
    // an undefined name after non ASCII characters on its line (an "é", 2 bytes and 1 UTF-16
    // code unit, and a "😀", 4 bytes and 2 code units): `hello` starts at the byte 23 of the
    // second line, which is the code unit 20
    std::string text = "x: int = 1\n"
                       "s: str = \"\xc3\xa9\xf0\x9f\x98\x80\"; y = hello\n";
    String const uri(URI.c_str());
    store.open(uri, text, 1);

    jsonrpc::Value params = DocumentStore::publish_diagnostics_params(
        uri, store.diagnostics(uri), store.text(uri));
    REQUIRE(params.find("uri")->as_string() == URI);
    jsonrpc::Value const* diagnostics = params.find("diagnostics");
    REQUIRE(diagnostics != nullptr);
    REQUIRE(diagnostics->is_array());
    REQUIRE(diagnostics->as_array().size() == 1);

    jsonrpc::Value const& diagnostic = diagnostics->as_array()[0];
    // the LSP range: a 0 based line, UTF-16 columns
    REQUIRE(diagnostic_range(diagnostic) == "1:20-1:25");
    REQUIRE(diagnostic.find("severity")->is_int());
    REQUIRE(diagnostic.find("severity")->as_int() == 1);
    REQUIRE(diagnostic.find("code")->as_string() == "E-name-undefined");
    REQUIRE(diagnostic.find("source")->as_string() == "lython");
    REQUIRE(diagnostic.find("message")->as_string().find("hello") != std::string::npos);
    // nothing of the lython record is left
    REQUIRE(diagnostic.find("file") == nullptr);
    REQUIRE(diagnostic.find("related") == nullptr);
}

TEST_CASE("LSP_Diagnostic_Severity") {
    REQUIRE(lsp_severity(Severity::Error) == 1);
    REQUIRE(lsp_severity(Severity::Warning) == 2);
    REQUIRE(lsp_severity(Severity::Info) == 3);
    REQUIRE(lsp_severity(Severity::Hint) == 4);

    std::string text = "a = 1\n";
    Diagnostic warning;
    warning.code     = "W-test";
    warning.severity = Severity::Warning;
    warning.message  = "a warning";
    // the range of a token: an end column, no end line (it ends on its own line)
    warning.range    = DiagnosticRange::of(1, 0, 1);
    jsonrpc::Value json = lsp_diagnostic_json(warning, text);
    REQUIRE(json.find("severity")->as_int() == 2);
    REQUIRE(diagnostic_range(json) == "0:0-0:1");

    // a diagnostic without a location is put at the start of the document
    Diagnostic nowhere;
    nowhere.severity = Severity::Hint;
    json             = lsp_diagnostic_json(nowhere, text);
    REQUIRE(json.find("severity")->as_int() == 4);
    REQUIRE(diagnostic_range(json) == "0:0-0:0");
}

TEST_CASE("LSP_Hover") {
    DocumentStore store;
    std::string text = "def greet(name: str) -> str:\n"
                       "    \"\"\"Say hello.\"\"\"\n"
                       "    return \"hello \" + name\n"
                       "\n"
                       "count: int = 3\n";
    store.open(String(URI.c_str()), text, 1);

    Document const* doc = store.document(String(URI.c_str()));
    REQUIRE(doc != nullptr);
    REQUIRE(doc->mod != nullptr);
    REQUIRE(doc->sema != nullptr);
    // the name of the definition: its type and its docstring
    std::string value = hover_value(store, 0, 5);
    REQUIRE(value == "```python\nCallable[[str], str]\n```\n\nSay hello.");
    // the signature is the type of the definition, its own name is the range of the hover
    std::string range_text = hover_range(store, 0, 5);
    REQUIRE(range_text == "0:4-0:9");
    REQUIRE(value.find("str") != std::string::npos);
    REQUIRE(value.find("Say hello.") != std::string::npos);

    // a variable: its type
    std::string variable = hover_value(store, 4, 1);
    REQUIRE(variable == "```python\nint\n```");

    // a name that is bound: its type, and the range of the name is the word of the source
    REQUIRE(hover_value(store, 4, 0) == "```python\nint\n```");
    REQUIRE(hover_range(store, 4, 1) == "4:0-4:5");

    // a document that was never opened: nothing
    DocumentStore other;
    REQUIRE(hover_value(other, 0, 0).empty());
}

TEST_CASE("LSP_Hover_Classes") {
    DocumentStore store;
    std::string text = "class Point:\n"
                       "    \"\"\"A point.\"\"\"\n"
                       "    def __init__(self, x: int, y: int):\n"
                       "        self.x = x\n"
                       "\n"
                       "    def move(self, dx: int) -> int:\n"
                       "        return self.x + dx\n"
                       "\n"
                       "\n"
                       "def use(pt: Point) -> int:\n"
                       "    total = pt.x + pt.y\n"
                       "    return total\n"
                       "\n"
                       "\n"
                       "p = Point(1, 2)\n";
    store.open(String(URI.c_str()), text, 1);

    // the name of a class: its type and its docstring (a class is not a function: the name is
    // read from the ClassDef, not from the FunctionDef cast of it)
    REQUIRE(hover_value(store, 0, 8) == "```python\nType\n```\n\nA point.");
    REQUIRE(hover_range(store, 0, 8) == "0:6-0:11");

    // a name of the class body: the attribute of a value, and a parameter of the method
    REQUIRE(hover_value(store, 10, 15) == "```python\nint\n```");
    // the attribute `x` of `self.x`: the type of the attribute
    REQUIRE(hover_value(store, 6, 20) == "```python\nint\n```");
    // a use of a parameter is a name of the scope of its function: the hover is the type sema
    // stored on the node (`dx` of `return self.x + dx`), not the binding of the module
    REQUIRE(hover_value(store, 6, 24) == "```python\nint\n```");
    REQUIRE(hover_range(store, 6, 24) == "6:24-6:26");
    // the name of a parameter on the line of its definition (`x` of `__init__(self, x: int`): the
    // type sema bound to it in the signature, not the signature of the method
    REQUIRE(hover_value(store, 2, 23) == "```python\nint\n```");
    REQUIRE(hover_range(store, 2, 23) == "2:23-2:24");
    // the annotation `int` of `x: int` is a name of a type: sema types it `Type` (the known limit
    // of docs/lsp.rst, a class or a type shows `Type`, not its name)
    REQUIRE(hover_value(store, 2, 27) == "```python\nType\n```");

    // a class reference: the class it is an instance of
    REQUIRE(hover_value(store, 14, 6) == "```python\nType\n```\n\nA point.");
}

TEST_CASE("LSP_Hover_Scope") {
    // the hover is about the definition under the cursor, not about the name of the module: a
    // local, a method and a parameter of the same word as a module function are other definitions
    DocumentStore store;
    std::string text = "def greet(name: str) -> str:\n"
                       "    \"\"\"Say hello.\"\"\"\n"
                       "    return \"hello \" + name\n"
                       "\n"
                       "class Point:\n"
                       "    def greet(self, who: str) -> str:\n"
                       "        return who\n"
                       "\n"
                       "def use() -> str:\n"
                       "    greet = 3\n"
                       "    return greet\n";
    store.open(String(URI.c_str()), text, 1);

    // the module function: its signature and its docstring
    REQUIRE(hover_value(store, 0, 4) == "```python\nCallable[[str], str]\n```\n\nSay hello.");
    // the method of the class: the module function of the same name is another definition, so the
    // hover is the method, whose type sema bound to it (its first argument is the class)
    REQUIRE(hover_value(store, 5, 9) == "```python\nCallable[[Point, str], str]\n```");
    REQUIRE(hover_range(store, 5, 9) == "5:8-5:13");
    // a local of a function that shadows the module function: its own type, not the function
    REQUIRE(hover_value(store, 9, 5) == "```python\ni32\n```");
    REQUIRE(hover_value(store, 10, 12) == "```python\ni32\n```");
    // a use of a parameter of the method: its own type
    REQUIRE(hover_value(store, 6, 15) == "```python\nstr\n```");
}

TEST_CASE("LSP_Hover_Short_Names") {
    // names of one letter: the first occurrence of the letter on the line is inside the keyword
    // (`def f`, `class s`) or inside another word (`self.p`, `pt.p`), the hover finds the word
    DocumentStore store;
    std::string text = "def f() -> int:\n"            // 0
                       "    \"\"\"Module f.\"\"\"\n"  // 1
                       "    return 1\n"                 // 2
                       "\n"                             // 3
                       "class s:\n"                     // 4
                       "    p: int\n"                   // 5
                       "\n"                             // 6
                       "    def f(self, a: str) -> str:\n"  // 7
                       "        q = self.p\n"           // 8
                       "        return a\n"             // 9
                       "\n"                             // 10
                       "def e() -> int:\n"              // 11
                       "    pt = s()\n"                 // 12
                       "    return pt.p\n";             // 13
    store.open(String(URI.c_str()), text, 1);

    // `def f` at module level: its own signature and docstring, on its first character too
    REQUIRE(hover_value(store, 0, 4) == "```python\nCallable[[], int]\n```\n\nModule f.");
    REQUIRE(hover_range(store, 0, 4) == "0:4-0:5");
    // `def e`: the `e` of `def` is not the name
    REQUIRE(hover_value(store, 11, 4) == "```python\nCallable[[], int]\n```");
    REQUIRE(hover_range(store, 11, 4) == "11:4-11:5");
    // `class s`: the `s` of `class` is not the name
    REQUIRE(hover_value(store, 4, 6) == "```python\nType\n```");
    REQUIRE(hover_range(store, 4, 6) == "4:6-4:7");
    // the method `f`: its own signature, not the module function `f`
    REQUIRE(hover_value(store, 7, 8) == "```python\nCallable[[s, str], str]\n```");
    REQUIRE(hover_range(store, 7, 8) == "7:8-7:9");
    // the parameter `a` on the line of the method, and its use
    REQUIRE(hover_value(store, 7, 16) == "```python\nstr\n```");
    REQUIRE(hover_range(store, 7, 16) == "7:16-7:17");
    REQUIRE(hover_value(store, 9, 15) == "```python\nstr\n```");
    // `self.p` and `pt.p`: the `p` of the attribute, not the `p` of `self` / `pt`
    REQUIRE(hover_value(store, 8, 17) == "```python\nint\n```");
    REQUIRE(hover_range(store, 8, 17) == "8:17-8:18");
    REQUIRE(hover_value(store, 13, 14) == "```python\nint\n```");
    REQUIRE(hover_range(store, 13, 14) == "13:14-13:15");
}

TEST_CASE("LSP_Hover_Unicode") {
    DocumentStore store;
    // a name after a non ASCII character on the same line: the columns of the AST are bytes, the
    // positions of the client are UTF-16 code units
    std::string text = "\xc3\xa9\xc3\xa9 = 1; zz = 2\n";  // "éé = 1; zz = 2\n"
    store.open(String(URI.c_str()), text, 1);

    // `zz` starts at the byte 10, which is the code unit 8: the hover finds it at either
    REQUIRE(hover_value(store, 0, 8) == "```python\ni32\n```");
    REQUIRE(hover_value(store, 0, 9) == "```python\ni32\n```");
    REQUIRE(hover_range(store, 0, 8) == "0:8-0:10");
}

TEST_CASE("LSP_Hover_No_Name") {
    DocumentStore store;
    std::string text = "x: int = 1\n"
                       "y = x\n"
                       "\n"
                       "undefined_name\n";
    store.open(String(URI.c_str()), text, 1);

    // a name that is not bound: nothing to show
    REQUIRE(hover_value(store, 3, 3).empty());
    // a line with no name at all (a blank line): nothing
    REQUIRE(hover_value(store, 2, 0).empty());
    // a position past the end of the document: nothing
    REQUIRE(hover_value(store, 9, 0).empty());
    REQUIRE(hover_value(store, 0, 99).empty());
    // a document with a syntax error: nothing, and no crash
    DocumentStore broken;
    broken.open(String(URI.c_str()), "def (\n", 1);
    REQUIRE(hover_value(broken, 0, 2).empty());
}

TEST_CASE("LSP_Hover_Builtin") {
    DocumentStore store;
    std::string text = "n = len(\"abc\")\n";
    store.open(String(URI.c_str()), text, 1);

    Document const* doc = store.document(String(URI.c_str()));

    // a builtin function: its type
    std::string value = hover_value(store, 0, 5);
    REQUIRE(value.find("Callable") != std::string::npos);
}

// --------------------------------------------------------------------------------------------
// The navigation: textDocument/definition and textDocument/references

namespace {

// the parameters of a navigation request: the document and the position of the cursor
jsonrpc::Value navigation_params(std::string const& uri, int line, int character) {
    jsonrpc::Object params;
    params.emplace_back("textDocument", jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(uri)}}));
    jsonrpc::Object position;
    position.emplace_back("line", jsonrpc::Value(line));
    position.emplace_back("character", jsonrpc::Value(character));
    params.emplace_back("position", jsonrpc::Value(std::move(position)));
    return jsonrpc::Value(std::move(params));
}

// the directory the fixtures are copied into: one for the run of the test, removed again at the
// end of it (navigation_clean). The fixtures are not copied next to the binary: the build
// directory is shared by the tests of the process
std::string nav_directory() {
    namespace fs = std::filesystem;
    static std::string directory;
    if (directory.empty()) {
        fs::path const path =
            fs::temp_directory_path() / ("lsp_nav_" + std::to_string(static_cast<long>(::getpid())));
        std::error_code err;
        fs::remove_all(path, err);
        fs::create_directories(path, err);
        directory = path.string();
    }
    return directory;
}

// the uris of the fixtures of the navigation: the uri of a document is the uri of its file, the
// directory of that uri is where its imports are looked for (DocumentStore::analyse), so the
// fixtures are copied into a directory of the test and opened under the uri of that file
// the uris of the documents of the navigation test: the uri of a document is the uri of its file
// (the directory of that uri is where its imports are looked for, DocumentStore::analyse), and the
// fixtures are copied into the directory of the test (navigation_open)
std::string const NAV_MAIN_URI = "file://" + nav_directory() + "/main.py";
std::string const NAV_GREETER_URI = "file://" + nav_directory() + "/greeter.py";

// the fixtures of the navigation, copied into a directory of the test and read back: the
// directory of the document is where its imports are looked for (DocumentStore::analyse), so
// `main.py` reads the `greeter.py` next to it
std::string navigation_fixtures() {
    namespace fs = std::filesystem;
    fs::path const fixtures = fs::path(_SOURCE_DIRECTORY) / "tests" / "cases" / "lsp";
    for (char const* name: {"main.py", "greeter.py"}) {
        std::ifstream in(fixtures / name);
        std::ofstream out(fs::path(nav_directory()) / name);
        REQUIRE(out.good());
        out << in.rdbuf();
    }
    std::ifstream in(fs::path(nav_directory()) / "main.py");
    std::string   text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return text;
}

// the navigation store of a test: the fixtures copied into a directory of the test, `main.py`
// opened in it under its uri
void navigation_open(DocumentStore& store, std::string& text) {
    text = navigation_fixtures();
    // the directory of the fixtures is an import path too: the modules of the analysis are looked
    // up in the paths of the importer (ImportLib), and the uri of the document is a name of the
    // test, not a path of the disk
    store.add_import_path(String(nav_directory().c_str()));
    store.open(String(NAV_MAIN_URI.c_str()), text, 1);
}

// the fixtures of the test are removed again
void navigation_clean() {
    std::error_code err;
    std::filesystem::remove_all(nav_directory(), err);
}

// the answer of a request as a list of "uri#line-line", "" when the answer is null
std::string navigation_answer(jsonrpc::Value const& result) {
    if (result.is_null()) {
        return std::string();
    }
    REQUIRE(result.is_array());
    std::string out;
    for (jsonrpc::Value const& location: result.as_array()) {
        REQUIRE(location.is_object());
        jsonrpc::Value const* uri   = location.find("uri");
        jsonrpc::Value const* range = location.find("range");
        REQUIRE(uri != nullptr);
        REQUIRE(range != nullptr);
        if (!out.empty()) {
            out += " ";
        }
        out += uri->as_string();
        out += "#";
        out += diagnostic_range(location);
    }
    return out;
}

std::string definition_at(DocumentStore& store, std::string const& uri, int line, int character) {
    return navigation_answer(definition(store, navigation_params(uri, line, character)));
}

std::string references_at(DocumentStore& store, std::string const& uri, int line, int character,
                          bool include_declaration = false) {
    jsonrpc::Value params = navigation_params(uri, line, character);
    if (include_declaration) {
        jsonrpc::Object context;
        context.emplace_back("includeDeclaration", jsonrpc::Value(include_declaration));
        params.as_object().push_back({"context", jsonrpc::Value(std::move(context))});
    }
    return navigation_answer(references(store, std::move(params)));
}

}  // namespace

TEST_CASE("LSP_Definition_Import") {
    DocumentStore store;
    std::string   text;
    navigation_open(store, text);
    // the fixtures, tests/cases/lsp/main.py (the document) and tests/cases/lsp/greeter.py:
    //   main.py    0: from greeter import greet
    //              1: message = greet("world")
    //              2: greeting = message
    //              3: from greeter import greet as hi
    //              5: other = hi("lython")
    //              7: import greeter
    //              9: print(greeter.shout("again"))
    //             10: print(undefined_name)
    //             13: def main():
    //             17: main()
    //   greeter.py 0: def greet(name: str) -> str:
    //              4: def shout(name: str) -> str:
    //
    // the module the server read is the file the importer looked `greeter` up in: the directory
    // of the document, which is the one the fixtures were copied into
    std::string const greeter = "file://" + (std::filesystem::path(nav_directory()) / "greeter.py")
                                    .string();
    std::string const greet_def = greeter + "#0:4-0:9";
    std::string const shout_def = greeter + "#3:4-3:9";

    // the word of an import (`from greeter import greet`): the `def` it names in greeter.py. The
    // server reads the module from the file it is named after: the text of the client is the text
    // of the opened document only
    REQUIRE(definition_at(store, NAV_MAIN_URI, 0, 21) == greet_def);
    // the alias of the same import (`from greeter import greet as hi`): the same `def`, at the
    // same place — one definition, two words. The module word of the same line is the module
    // itself, so the alias must not be answered with it
    REQUIRE(definition_at(store, NAV_MAIN_URI, 3, 29) == greet_def);
    // the name an alias is made of (`greet` of `from greeter import greet as hi`): sema binds the
    // alias only, so the name is looked for in the module the import names
    REQUIRE(definition_at(store, NAV_MAIN_URI, 3, 21) == greet_def);
    // the local call site of the imported name: the same `def`, in the module that defines it
    REQUIRE(definition_at(store, NAV_MAIN_URI, 1, 10) == greet_def);
    // the alias at its use
    REQUIRE(definition_at(store, NAV_MAIN_URI, 5, 9) == greet_def);
    // the module word of `import greeter`: the module itself, at its first line
    REQUIRE(definition_at(store, NAV_MAIN_URI, 7, 9) == greeter + "#0:0-0:5");
    // the attribute of an imported module (`greeter.shout`): the `def` that module holds
    REQUIRE(definition_at(store, NAV_MAIN_URI, 9, 16) == shout_def);
    // a name of the document itself that is bound to a value: the target of its assignment, not
    // the expression it is bound to
    REQUIRE(definition_at(store, NAV_MAIN_URI, 2, 3) == NAV_MAIN_URI + "#2:0-2:8");
    // a name of the document that is bound by the last statements of the module
    REQUIRE(definition_at(store, NAV_MAIN_URI, 17, 1) == NAV_MAIN_URI + "#0:4-0:8");
    // a name that is not bound: no definition
    REQUIRE(definition_at(store, NAV_MAIN_URI, 10, 8).empty());
    // the attribute of a name that is bound but holds no module (`greeting` of
    // `greeting.upper()`): sema resolves no attribute of a value that is not a module, and the
    // module holds no name of that word, so the definition is the word itself
    REQUIRE(definition_at(store, NAV_MAIN_URI, 2, 11) == NAV_MAIN_URI + "#1:10-1:24");
    // a document that was never opened: no definition
    REQUIRE(definition_at(store, "file:///lsp_nav/nope.py", 0, 0).empty());

    // the references of the imported name: its use in the document, and the `def` itself when the
    // declaration is asked for
    std::string const uses = NAV_MAIN_URI + "#1:10-1:15 " + NAV_MAIN_URI + "#14:10-14:15";
    REQUIRE(references_at(store, NAV_MAIN_URI, 0, 21) == uses);
    REQUIRE(references_at(store, NAV_MAIN_URI, 0, 21, true) == greet_def + " " + uses);
    // the references of a name of the document itself: the target of the assignment that binds it
    // is the declaration of the name, not a use of it, so it is answered only when the
    // declaration is asked for; its use is a reference
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3) == "");
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3, true) ==
            NAV_MAIN_URI + "#2:0-2:8 " + NAV_MAIN_URI + "#2:11-2:18");
    // the same request again: the answer is the same
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3, true) ==
            NAV_MAIN_URI + "#2:0-2:8 " + NAV_MAIN_URI + "#2:11-2:18");
    // the same request a third time
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3, true) ==
            NAV_MAIN_URI + "#2:0-2:8 " + NAV_MAIN_URI + "#2:11-2:18");
    // the same request a fourth time
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3, true) ==
            NAV_MAIN_URI + "#2:0-2:8 " + NAV_MAIN_URI + "#2:11-2:18");
    // the same request a fifth time
    REQUIRE(references_at(store, NAV_MAIN_URI, 2, 3, true) ==
            NAV_MAIN_URI + "#2:0-2:8 " + NAV_MAIN_URI + "#2:11-2:18");
    // a name that is not bound: no references
    REQUIRE(references_at(store, NAV_MAIN_URI, 10, 8).empty());

    // the references of a definition asked from the document that defines it: the client opened
    // greeter.py too, so its own uses are answered under the uri the client opened it under
    store.open(String(NAV_GREETER_URI.c_str()),
               std::string("def greet(name: str) -> str:\n"
                           "    return \"hello \" + name\n"),
               1);
    REQUIRE(references_at(store, NAV_GREETER_URI, 0, 5) ==
            NAV_GREETER_URI + "#0:4-0:9 " + NAV_MAIN_URI + "#1:10-1:15 " +
                NAV_MAIN_URI + "#14:10-14:15");

    navigation_clean();
}