// The language server protocol of `lython lsp`: the positions (LSP counts lines from 0 and
// columns in UTF-16 code units, lython counts lines from 1 and columns in bytes), the documents
// the server holds and `textDocument/hover`.

#include <catch2/catch_all.hpp>

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lsp/lsp.h"
#include "parser/parser.h"

#include "os/process.h"
#include "utilities/names.h"
#include "utilities/strings.h"

#include <sema/importlib.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace lython;

namespace {

// the uri of the document of the tests
std::string const URI = "file:///lsp_test.py";

// the lines of a text, the newline of each of them kept
std::vector<std::string> split_lines(std::string const& text) {
    std::vector<std::string> lines;
    std::size_t              at = 0;
    while (at < text.size()) {
        std::size_t const end = text.find('\n', at);
        if (end == std::string::npos) {
            lines.push_back(text.substr(at));
            break;
        }
        lines.push_back(text.substr(at, end + 1 - at));
        at = end + 1;
    }
    return lines;
}

// the column of the whole word `word` of the line `line`: the word is not found inside another one
// (`greet` is not the `greet` of `greeter`)
std::size_t whole_word(std::string const& line, std::string const& word) {
    std::size_t at = line.find(word);
    while (at != std::string::npos) {
        bool const before = at != 0 && (isalnum(static_cast<unsigned char>(line[at - 1])) ||
                                        line[at - 1] == '_');
        std::size_t const after = at + word.size();
        bool const after_word = after < line.size() &&
                                (isalnum(static_cast<unsigned char>(line[after])) ||
                                 line[after] == '_');
        if (!before && !after_word) {
            return at;
        }
        at = line.find(word, at + 1);
    }
    return std::string::npos;
}

// the value of the contents of a hover result, "" when there is none
std::string hover_text(jsonrpc::Value const& result);

// the hover of `line:character` of the document `uri` (the helpers below send URI)
std::string hover_value(DocumentStore& store, String const& uri, int line, int character);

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

std::string hover_value(DocumentStore& store, String const& uri, int line, int character) {
    jsonrpc::Object params;
    params.emplace_back("textDocument",
                        jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(std::string(uri))}}));
    jsonrpc::Object position_object;
    position_object.emplace_back("line", jsonrpc::Value(line));
    position_object.emplace_back("character", jsonrpc::Value(character));
    params.emplace_back("position", jsonrpc::Value(std::move(position_object)));
    return hover_text(hover(store, jsonrpc::Value(std::move(params))));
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

TEST_CASE("LSP_Documents_Two_Documents") {
    // two documents of a package in one store: the one that imports a name of the other one, and
    // the hover of the name the import brings in.
    //
    // The package is written in a directory of its own under the temporary directory of the
    // system (never in the working directory of the tests), given to the store as an import path
    // with `DocumentStore::add_import_path`. The store reads it from there: `ImportLib::importfile`
    // passes its own paths to `internal_importfile` -> `lookup_module`, which looks the module up
    // in each of them (src/sema/importlib.cpp:323-332, :380-381), so the test depends on neither
    // the working directory nor the PYTHONPATH of the process. The directory is removed at the end
    // of the test, and by the guard below when a REQUIRE fails.
    //
    // a directory of its own: the process id makes it unique in the temporary directory, the
    // counter the runs of the same test that follow
    static int runs = 0;
    std::filesystem::path folder = std::filesystem::temp_directory_path() /
                                   ("lython-lsp-two-documents-" + std::to_string(os::pid()) + "-" +
                                    std::to_string(++runs));
    struct Remove {
        std::filesystem::path path;
        ~Remove() {
            std::error_code err;
            std::filesystem::remove_all(path, err);
        }
    } guard{folder};
    std::filesystem::create_directories(folder / "pkg");

    std::string const module_name = "lsp_two_documents_greeter";
    std::string const package_text = "def greet(name: str) -> str:\n"
                                     "    \"\"\"Say hello.\"\"\"\n"
                                     "    return \"hello \" + name\n";
    std::string const main_text    = "from pkg." + module_name + " import greet\n"
                                     "\n"
                                     "\n"
                                     "def run() -> str:\n"
                                     "    \"\"\"Use the greeter.\"\"\"\n"
                                     "    return greet(\"lython\")\n";
    String const package_uri((folder / "pkg" / (module_name + ".py")).string().c_str());
    String const main_uri((folder / "main.py").string().c_str());
    {
        std::ofstream file(folder / "pkg" / (module_name + ".py"));
        REQUIRE(file.is_open());
        file << package_text;
    }

    std::string const signature = "```python\nCallable[[str], str]\n```\n\nSay hello.";

    // the document of the package alone: the definition is there
    DocumentStore package;
    package.open(package_uri, std::string(package_text), 1);
    REQUIRE(hover_value(package, package_uri, 0, 4) == signature);

    DocumentStore store;
    store.add_import_path(String(folder.string().c_str()));
    store.open(main_uri, std::string(main_text), 1);

    // the analysis of the importing document: the import is found in the import path of the store,
    // no diagnostic
    REQUIRE(store.diagnostics(main_uri).empty());

    // The cursors come from the fixture lines themselves, the way tests/cli/lsp_cross_document.py
    // computes them: each line is asserted, the word is looked for in that line as a whole word
    // (so `greet` is not the `greet` of `greeter` of the import line), and the column is the
    // column of that word in that line.
    std::vector<std::string> const lines = split_lines(main_text);
    REQUIRE(lines.size() == 6);

    // `    return greet("lython")` is the line 5: its `greet` is the use of the imported name, and
    // it is the function of the package
    REQUIRE(lines[5] == "    return greet(\"lython\")\n");
    std::size_t const used_column = whole_word(lines[5], "greet");
    REQUIRE(used_column == 11);
    REQUIRE(hover_value(store, main_uri, 5, static_cast<int>(used_column)) == signature);

    // `def run() -> str:` is the line 3: its `run` is the name of the importing document itself,
    // whose signature is its own, not the one of the package
    REQUIRE(lines[3] == "def run() -> str:\n");
    std::size_t const run_column = whole_word(lines[3], "run");
    REQUIRE(run_column == 4);
    REQUIRE(hover_value(store, main_uri, 3, static_cast<int>(run_column)) ==
            "```python\nCallable[[], str]\n```\n\nUse the greeter.");

    // the document of the package is answered in the same store
    store.open(package_uri, std::string(package_text), 1);
    REQUIRE(hover_value(store, package_uri, 0, 4) == signature);
}

// --------------------------------------------------------------------------------------------
// The navigation: textDocument/definition and textDocument/references

namespace {

// the parameters of a navigation request: the document and the position of the cursor
jsonrpc::Value navigation_params(std::string const& uri, int line, int character) {
    jsonrpc::Object params;
    params.emplace_back("textDocument",
                        jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(uri)}}));
    jsonrpc::Object position;
    position.emplace_back("line", jsonrpc::Value(line));
    position.emplace_back("character", jsonrpc::Value(character));
    params.emplace_back("position", jsonrpc::Value(std::move(position)));
    return jsonrpc::Value(std::move(params));
}

// the source of a fixture of the navigation (tests/cases/lsp/), read from the source directory
std::string navigation_source(std::string const& file) {
    namespace fs = std::filesystem;
    std::ifstream in(fs::path(_SOURCE_DIRECTORY) / "tests" / "cases" / "lsp" / file);
    REQUIRE(in.good());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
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

// a workspace of the navigation test: the two fixtures, in a directory of their own, which is both
// the working directory of the process for the run of the test case and an import path of the
// analysis
//
// The modules are looked up in the working directory of the process first
// (ImportLib::lookup_module), so a test that ran with a `nav_greeter.py` of its own working
// directory would read that one instead of the fixture. The fixtures are therefore copied into a
// directory of the test, the working directory is changed into it, and the directory of the test is
// added to the import paths of the store: the analysis reads the fixture, and the uris of the
// documents are the paths of that directory.
struct nav_workspace {
    std::string directory;
    std::string previous;
    std::string main_uri;
    std::string greeter_uri;
    // the modules are looked up in the working directory of the process first
    // (ImportLib::lookup_module): the working directory is changed into the directory of the test
    // for the run of the test case, and the directory of the test is an import path of the
    // analysis too (the working directory of the process is read once, when the process starts)
    bool moved = false;

    explicit nav_workspace(std::string const& main_text, std::string const& greeter_text) {
        namespace fs = std::filesystem;
        fs::path const base =
            fs::temp_directory_path() /
            ("lsp_nav_" + std::to_string(static_cast<long>(os::pid())) + "_" + name());
        std::error_code err;
        fs::remove_all(base, err);
        fs::create_directories(base, err);
        directory = base.string();

        // the working directory of the process is read once, when it starts: the test changes it
        // for the run of the case and puts it back after it (std::filesystem, so that the test
        // builds on Windows too)
        std::error_code cwd_err;
        if (fs::path const current = fs::current_path(cwd_err); !cwd_err) {
            previous = current.string();
        }
        if (fs::current_path(fs::path(directory), cwd_err); !cwd_err) {
            moved = true;
        }
        // the fixtures are named after the module the document imports: the importer looks the
        // module up by the name of the import, in the directory of the document
        write("nav_greeter.py", greeter_text);
        write("main.py", main_text);
        main_uri    = "file://" + directory + "/main.py";
        greeter_uri = "file://" + directory + "/nav_greeter.py";
    }

    nav_workspace(nav_workspace const&) = delete;
    nav_workspace& operator=(nav_workspace const&) = delete;

    ~nav_workspace() {
        if (moved && !previous.empty()) {
            std::error_code err;
            std::filesystem::current_path(std::filesystem::path(previous), err);
        }
        std::error_code err;
        std::filesystem::remove_all(directory, err);
    }

    // the text of a fixture, read back from the directory of the test
    std::string read(std::string const& file) const {
        std::ifstream in(std::filesystem::path(directory) / file);
        REQUIRE(in.good());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

  private:
    static std::string name() {
        static std::atomic<unsigned long> counter{0};
        return std::to_string(counter.fetch_add(1));
    }

    void write(std::string const& file, std::string const& text) const {
        std::ofstream out(std::filesystem::path(directory) / file);
        REQUIRE(out.good());
        out << text;
        out.flush();
    }
};

}  // namespace

TEST_CASE("LSP_Definition_Import") {
    // the fixtures, tests/cases/lsp/main.py (the document) and tests/cases/lsp/greeter.py
    nav_workspace workspace(navigation_source("main.py"), navigation_source("greeter.py"));
    std::string const main_uri    = workspace.main_uri;
    std::string const greeter_uri = workspace.greeter_uri;
    // the `def` of greeter.py, the two places the navigation answers them at
    std::string const greet_def = greeter_uri + "#0:4-0:9";
    std::string const shout_def = greeter_uri + "#4:4-4:9";

    DocumentStore store;
    // the directory of the fixtures is an import path of the analysis: the working directory of
    // the process is read once, when the process starts (python_paths), and it is the directory the
    // test binary was started in
    store.add_import_path(String(workspace.directory.c_str()));
    store.open(String(main_uri.c_str()), workspace.read("main.py"), 1);
    //   main.py         0: import nav_greeter
    //                   1: from nav_greeter import greet
    //                   2: from nav_greeter import shout as yell
    //                   3: message = greet("world")
    //                   4: greeting = message
    //                   5: print(nav_greeter.shout("again"))
    //                   6: print(yell("x"))
    //                   7: print(undefined_name)
    //                   8: (empty)
    //                   9: (empty)
    //                  10: def helper(count: int) -> int:
    //                  11:     total = count + 1
    //                  12:     return total
    //                  13: (empty)
    //                  14: (empty)
    //                  15: def main():
    //                  16:     print(helper(2))
    //                  17:     print(greeting)
    //                  18: (empty)
    //                  19: (empty)
    //                  20: main()
    //                  23: def other():
    //                  24:     message = 2
    //                  25:     print(message)
    //                  28: def greet2(greet):
    //                  29:     return greet
    //                  32-78: g1 (global), C2 (class body), g2 (comprehension), g3 (local
    //                         import), g4 (`s += greeting`), g5 (except as), g6 (match),
    //                         g7 (`import message.path`), g8 (del), g9 (first iterable of a
    //                         comprehension, line 82): see the probes below
    //   nav_greeter.py  0: def greet(name: str) -> str:
    //                   1:     return "hello " + name
    //                   2: (empty)
    //                   3: (empty)
    //                   4: def shout(name: str) -> str:
    //                   5:     return "HELLO " + name

    // --- the word of an import: the definition it names in the module that defines it

    // the module of the import is the file of greeter.py: the module word is the module itself,
    // answered at the first line of the file it was read from, to its last line
    REQUIRE(definition_at(store, main_uri, 0, 12) == greeter_uri + "#0:0-4:26");
    // `from nav_greeter import greet`: the `def` in greeter.py
    REQUIRE(definition_at(store, main_uri, 1, 26) == greet_def);
    // `from nav_greeter import shout as yell`: the alias at its word is the `def` it renames
    REQUIRE(definition_at(store, main_uri, 2, 34) == shout_def);
    // the name an alias is made of (`shout` of the same statement): sema binds the alias only, so
    // the name is looked for in the module the import names
    REQUIRE(definition_at(store, main_uri, 2, 26) == shout_def);
    // the module word of `from nav_greeter import greet`: the module itself, in the file it was
    // read from
    REQUIRE(definition_at(store, main_uri, 1, 10) == greeter_uri + "#0:0-4:26");
    // the local call site of the imported name: the same `def`, in the module that defines it
    REQUIRE(definition_at(store, main_uri, 3, 12) == greet_def);
    // the alias at its use (`print(yell("x"))`)
    REQUIRE(definition_at(store, main_uri, 6, 8) == shout_def);
    // the attribute of an imported module (`nav_greeter.shout`): the `def` that module holds
    REQUIRE(definition_at(store, main_uri, 5, 21) == shout_def);


    // --- a name of the document: the target of the statement that binds it

    // `message = greet("world")`: the target of the assignment, not the value it is bound to
    REQUIRE(definition_at(store, main_uri, 3, 3) == main_uri + "#3:0-3:7");
    // `greeting = message`: the target of that assignment, from the use of `greeting`
    REQUIRE(definition_at(store, main_uri, 4, 3) == main_uri + "#4:0-4:8");
    REQUIRE(definition_at(store, main_uri, 17, 11) == main_uri + "#4:0-4:8");
    // the name of a definition: the definition itself (`def main():`)
    REQUIRE(definition_at(store, main_uri, 15, 6) == main_uri + "#15:4-15:8");
    REQUIRE(definition_at(store, main_uri, 20, 1) == main_uri + "#15:4-15:8");

    // --- a local of a function body: sema does not keep the binding of a scope it left
    //
    // The bindings of a function scope are dropped when the analysis of the module ends
    // (`Scope::~Scope`), so the definition of a local and of a parameter is not answered. The
    // hover does answer them: it reads the type sema stored on the node (LSP_Hover_Locals).
    REQUIRE(definition_at(store, main_uri, 11, 13).empty());
    REQUIRE(definition_at(store, main_uri, 12, 12).empty());
    // a local or a parameter that shadows a name of the module is not that name: the local
    // `message` of `other` and the parameter `greet` of `greet2` have no definition either
    REQUIRE(definition_at(store, main_uri, 24, 5).empty());
    REQUIRE(definition_at(store, main_uri, 25, 12).empty());
    REQUIRE(definition_at(store, main_uri, 29, 12).empty());
    // the scope rules (python's LEGB, tooling::local_names): a `global` name, a method reading a
    // name its class body binds, the value of an AugAssign and a name used after a comprehension
    // that binds it are the module binding
    REQUIRE(definition_at(store, main_uri, 35, 11) == main_uri + "#3:0-3:7");
    REQUIRE(definition_at(store, main_uri, 42, 16) == main_uri + "#4:0-4:8");
    REQUIRE(definition_at(store, main_uri, 47, 12) == main_uri + "#3:0-3:7");
    REQUIRE(definition_at(store, main_uri, 56, 10) == main_uri + "#4:0-4:8");
    // the first iterable of a comprehension is read in the scope around it (g9)
    REQUIRE(definition_at(store, main_uri, 82, 42) == main_uri + "#3:0-3:7");
    REQUIRE(definition_at(store, main_uri, 82, 13).empty());
    // the comprehension variable, a local import, `except as`, a match capture, the first
    // component of `import message.path` and `del` bind the name in their scope
    REQUIRE(definition_at(store, main_uri, 46, 12).empty());
    REQUIRE(definition_at(store, main_uri, 52, 12).empty());
    REQUIRE(definition_at(store, main_uri, 63, 16).empty());
    REQUIRE(definition_at(store, main_uri, 69, 20).empty());
    REQUIRE(definition_at(store, main_uri, 74, 12).empty());
    REQUIRE(definition_at(store, main_uri, 78, 9).empty());

    // --- the negative cases: a word that is bound to nothing has no definition
    REQUIRE(definition_at(store, main_uri, 7, 8).empty());
    REQUIRE(definition_at(store, "file:///lsp_nav/nope.py", 0, 0).empty());

    // --- the references of a definition

    // the imported name: its use in the document and the word of the import that names it (a use
    // of the `def`, whatever the cursor and includeDeclaration); the `def` itself is answered only
    // when it is asked for, and then last. The parameter `greet` of `greet2` shadows it: not a use
    REQUIRE(references_at(store, main_uri, 1, 26) ==
            main_uri + "#3:10-3:15 " + main_uri + "#1:24-1:29");
    REQUIRE(references_at(store, main_uri, 1, 26, true) ==
            main_uri + "#3:10-3:15 " + main_uri + "#1:24-1:29 " + greet_def);
    // the alias at its word (`from nav_greeter import shout as yell`): the alias is used as `yell`,
    // the name `shout` of the import and the alias word are uses of the `def` too, and the `def`
    // it renames is answered only when it is asked for
    REQUIRE(references_at(store, main_uri, 2, 34) ==
            main_uri + "#6:6-6:10 " + main_uri + "#2:24-2:29 " + main_uri + "#2:33-2:37");
    REQUIRE(references_at(store, main_uri, 2, 34, true) == main_uri + "#6:6-6:10 " + main_uri +
                                                                "#2:24-2:29 " + main_uri +
                                                                "#2:33-2:37 " + shout_def);
    // the attribute of an imported module: its use, the name `shout` of the import, and the `def`
    // when it is asked for. The alias `yell` carries another word: it is not looked for under
    // `shout` (see "Known limits of the navigation"). The cursor on that name of the import
    // answers the same list
    REQUIRE(references_at(store, main_uri, 5, 21) ==
            main_uri + "#5:18-5:23 " + main_uri + "#2:24-2:29");
    REQUIRE(references_at(store, main_uri, 5, 21, true) ==
            main_uri + "#5:18-5:23 " + main_uri + "#2:24-2:29 " + shout_def);
    REQUIRE(references_at(store, main_uri, 2, 26) ==
            main_uri + "#5:18-5:23 " + main_uri + "#2:24-2:29");
    // a name of the document: its target is the declaration, so the target is answered only when
    // the declaration is asked for, and once; the use of the name is a reference of it whatever
    // the client asks. The local `message` of `other` shadows it: neither its target (24:4) nor
    // its use (25:10) is a reference
    // The `global message` of g1 writes and reads the module binding (34:4, 35:10), and so does the
    // `return message` after the comprehension of g2 (47:11); the locals of g5-g7 are left out
    std::string const message_refs = main_uri + "#4:11-4:18 " + main_uri + "#34:4-34:11 " +
                                     main_uri + "#35:10-35:17 " + main_uri + "#47:11-47:18 " +
                                     main_uri + "#82:41-82:48";
    REQUIRE(references_at(store, main_uri, 3, 3) == message_refs);
    REQUIRE(references_at(store, main_uri, 3, 3, true) ==
            main_uri + "#3:0-3:7 " + message_refs);
    // `greeting`: read by main (17:10), by the method of C2 (its class body binds `greeting`, a
    // method does not see it) and by the value of `s += greeting` (56:9); the local import of g3
    // and the `del` of g8 are left out
    REQUIRE(references_at(store, main_uri, 4, 3) == main_uri + "#17:10-17:18 " + main_uri +
                                                         "#42:15-42:23 " + main_uri +
                                                         "#56:9-56:17");
    // a definition of the module itself: its use, and the name of the `def` as the declaration
    // when it is asked for, once and last
    REQUIRE(references_at(store, main_uri, 15, 6) == main_uri + "#20:0-20:4");
    REQUIRE(references_at(store, main_uri, 15, 6, true) ==
            main_uri + "#20:0-20:4 " + main_uri + "#15:4-15:8");
    // a parameter and a local of a function body: the binding is gone (see above)
    REQUIRE(references_at(store, main_uri, 11, 13).empty());
    REQUIRE(references_at(store, main_uri, 25, 12).empty());
    REQUIRE(references_at(store, main_uri, 28, 13).empty());
    // a name that is not bound: no references
    REQUIRE(references_at(store, main_uri, 7, 8).empty());

    // --- the references asked from the document that defines the name
    //
    // The client opened greeter.py too: the `def` of greeter.py is asked from that document, and
    // the uses in main.py — the document that read the module — are answered under the uri the
    // client opened main.py under
    store.open(String(greeter_uri.c_str()), workspace.read("nav_greeter.py"), 1);
    // asked from greeter.py: the same uses as from main.py, under the uri the client opened
    // main.py under, the word of the import that names the `def` included; the `def` is answered
    // as the declaration when it is asked for, once and last
    REQUIRE(references_at(store, greeter_uri, 0, 5) ==
            main_uri + "#3:10-3:15 " + main_uri + "#1:24-1:29");
    REQUIRE(references_at(store, greeter_uri, 0, 5, true) ==
            main_uri + "#3:10-3:15 " + main_uri + "#1:24-1:29 " + greet_def);
    // the `def shout`: its use through the attribute of the module and the name `shout` of the
    // import. The alias `yell` carries another word (see "Known limits of the navigation")
    REQUIRE(references_at(store, greeter_uri, 4, 5) ==
            main_uri + "#5:18-5:23 " + main_uri + "#2:24-2:29");
    REQUIRE(references_at(store, greeter_uri, 4, 5, true) ==
            main_uri + "#5:18-5:23 " + main_uri + "#2:24-2:29 " + shout_def);
    // the definition asked from the defining document is the same location
    REQUIRE(definition_at(store, greeter_uri, 0, 5) == greet_def);
}

TEST_CASE("LSP_References_Import_Names") {
    // `c = d = 3`: the two names share one value, the import word of one is not a reference of
    // the other
    nav_workspace workspace("from nav_greeter import c, d\nfrom nav_greeter import greet\n"
                            "print(c, d, greet)\n",
                            "def greet(name):\n    return name\n\n\nc = d = 3\n");
    std::string const main_uri    = workspace.main_uri;
    std::string const greeter_uri = workspace.greeter_uri;
    DocumentStore     store;
    store.add_import_path(String(workspace.directory.c_str()));
    store.open(String(main_uri.c_str()), workspace.read("main.py"), 1);
    REQUIRE(references_at(store, main_uri, 0, 24) ==
            main_uri + "#2:6-2:7 " + main_uri + "#0:24-0:25");
    REQUIRE(references_at(store, main_uri, 0, 27) ==
            main_uri + "#2:9-2:10 " + main_uri + "#0:27-0:28");
    // the definition of each import word and of each use is its own target of `c = d = 3`, and
    // the references asked from that target are the same (the import word does not depend on the
    // cursor)
    REQUIRE(definition_at(store, main_uri, 0, 24) == greeter_uri + "#4:0-4:1");
    REQUIRE(definition_at(store, main_uri, 0, 27) == greeter_uri + "#4:4-4:5");
    REQUIRE(definition_at(store, main_uri, 2, 6) == greeter_uri + "#4:0-4:1");
    REQUIRE(definition_at(store, main_uri, 2, 9) == greeter_uri + "#4:4-4:5");
    store.open(String(greeter_uri.c_str()), workspace.read("nav_greeter.py"), 1);
    REQUIRE(references_at(store, greeter_uri, 4, 4) ==
            main_uri + "#2:9-2:10 " + main_uri + "#0:27-0:28");
    // both files open, asked from main.py: the target `c` of nav_greeter.py is the declaration
    // (another tree of the same file), answered once and only when it is asked for
    REQUIRE(references_at(store, main_uri, 0, 24) ==
            main_uri + "#2:6-2:7 " + main_uri + "#0:24-0:25");
    REQUIRE(references_at(store, main_uri, 0, 24, true) ==
            main_uri + "#2:6-2:7 " + main_uri + "#0:24-0:25 " + greeter_uri + "#4:0-4:1");
    // an unsaved buffer of nav_greeter.py puts `def other` where the file has `def greet`: the
    // import of `greet` is not a reference of `other`
    store.open(String(greeter_uri.c_str()), "def other(name):\n    return name\n", 1);
    REQUIRE(references_at(store, greeter_uri, 0, 5).empty());
}

TEST_CASE("LSP_References_Many_Uses") {
    // a name used 2000 times: the references are collected and converted once each (a quadratic
    // dedupe over the JSON locations took minutes here)
    std::string text = "value = 1\n";
    for (int i = 0; i < 2000; i++) {
        text += "print(value)\n";
    }
    // (and the lines of the document are split once): ctest's timeout is the bound
    DocumentStore store;
    store.open(String("file:///lsp_many/main.py"), text, 1);
    std::string const found = references_at(store, "file:///lsp_many/main.py", 0, 1);
    REQUIRE(std::count(found.begin(), found.end(), ' ') == 1999);
}

TEST_CASE("LSP_References_Unrelated_Documents") {
    // two documents that do not import each other: the `value` of one is not a use of the other
    DocumentStore store;
    store.open(String("file:///lsp_two/a.py"), "value = 1\nprint(value)\n", 1);
    store.open(String("file:///lsp_two/b.py"), "value = 2\nprint(value)\n", 1);
    REQUIRE(references_at(store, "file:///lsp_two/a.py", 0, 1) == "file:///lsp_two/a.py#1:6-1:11");
}

TEST_CASE("LSP_Definition_Unread_Import") {
    // a name of a module that was not found is not looked for in the module of another import
    // statement, even one that holds that name
    nav_workspace workspace("from nav_greeter import x\nfrom nosuchmod import shout, d\n"
                            "print(shout, x, d)\n",
                            "def shout():\n    pass\n\n\nx = 1\nd = 9\na = 2\nb = 3\n");
    DocumentStore store;
    store.add_import_path(String(workspace.directory.c_str()));
    store.open(String(workspace.main_uri.c_str()), workspace.read("main.py"), 1);
    REQUIRE(definition_at(store, workspace.main_uri, 2, 13) == workspace.greeter_uri + "#4:0-4:1");
    REQUIRE(definition_at(store, workspace.main_uri, 2, 7).empty());
    REQUIRE(definition_at(store, workspace.main_uri, 2, 16).empty());
    // the name an unread import binds is not a name of the importer (`def helper`, `x = 1`), the
    // last import that binds a name wins, and a name is looked for under the name it is imported
    // as (`zz as b` binds `b`, and nav_greeter holds no `zz`)
    char const* const probes[] = {
        "from nosuch import helper as h\ndef helper():\n    pass\nprint(h)\n",
        "from nosuch import x as y\nx = 1\nprint(y)\n",
        "from nav_greeter import zz as b\nfrom nav_greeter import b as zz\nprint(b)\n",
        "from nav_greeter import a as q, x\nfrom nosuch import q\nprint(q)\n",
    };
    for (char const* probe: probes) {
        std::string const uri = "file://" + workspace.directory + "/probe.py";
        store.open(String(uri.c_str()), probe, 1);
        std::string const text(probe);
        int const last = int(std::count(text.begin(), text.end(), '\n')) - 1;
        REQUIRE(definition_at(store, uri, last, 6).empty());
    }
}

TEST_CASE("LSP_Definition_Native_Module") {
    // a module of the register VM (`sys`) is read from the runtime, not from a file: sema binds no
    // definition to its word, so the word of its import has no definition and no reference
    // (`docs/lsp.rst`, "Known limits of the navigation"). A name of a module that *was* read from
    // a file is still answered, so the two are told apart by the source, not by the word
    nav_workspace workspace("import sys\nimport nav_greeter\nprint(sys, nav_greeter)\n",
                            "def greet():\n    return 1\n");
    DocumentStore store;
    store.add_import_path(String(workspace.directory.c_str()));
    store.open(String(workspace.main_uri.c_str()), workspace.read("main.py"), 1);
    //   main.py         0: import sys
    //                   1: import nav_greeter
    //                   2: print(sys, nav_greeter)
    // the imports are read: no diagnostic. `sys` is the module of the runtime (line 0, column 7)
    REQUIRE(store.diagnostics(String(workspace.main_uri.c_str())).empty());
    REQUIRE(definition_at(store, workspace.main_uri, 0, 7).empty());
    REQUIRE(references_at(store, workspace.main_uri, 0, 7).empty());
    // `nav_greeter` of the next statement is a module that was read from a file: its definition is
    // the whole file it was read from (line 0, column 0), and its word on line 2 is a reference
    REQUIRE(definition_at(store, workspace.main_uri, 1, 7) == workspace.greeter_uri + "#0:0-1:0");
    REQUIRE(references_at(store, workspace.main_uri, 1, 7) ==
            workspace.main_uri + "#2:11-2:22 " + workspace.main_uri + "#1:7-1:18");
}

TEST_CASE("LSP_References_Escaped_Uri") {
    // a directory with a space: the client sends `%20`, the importer reads the decoded path
    namespace fs = std::filesystem;
    fs::path const base = fs::temp_directory_path() /
                          ("lsp nav " + std::to_string(static_cast<long>(os::pid())));
    fs::create_directories(base);
    std::ofstream(base / "sp.py") << "def greet():\n    pass\n";
    std::ofstream(base / "usesp.py") << "from sp import greet\ngreet()\n";
    std::string escaped = base.string();
    for (std::size_t at = escaped.find(' '); at != std::string::npos; at = escaped.find(' ', at)) {
        escaped.replace(at, 1, "%20");
    }
    std::string const sp_uri    = "file://" + escaped + "/sp.py";
    std::string const usesp_uri = "file://" + escaped + "/usesp.py";
    DocumentStore store;
    store.add_import_path(String(base.string().c_str()));
    store.open(String(usesp_uri.c_str()), "from sp import greet\ngreet()\n", 1);
    store.open(String(sp_uri.c_str()), "def greet():\n    pass\n", 1);
    std::string const found = references_at(store, sp_uri, 0, 5);
    std::error_code err;
    fs::remove_all(base, err);
    REQUIRE(found == usesp_uri + "#1:0-1:5 " + usesp_uri + "#0:15-0:20");
}

// --------------------------------------------------------------------------------------------
// The outline and the highlights: textDocument/documentSymbol, textDocument/documentHighlight

namespace {

// one symbol of an outline, as "name/kind/range" (both ranges are "line:char-line:char", the
// whole of the symbol and its selection range), and its children after a " " of their own: the
// tree is written in the order the server answered it
std::string symbol_text(jsonrpc::Value const& symbol) {
    REQUIRE(symbol.is_object());
    jsonrpc::Value const* name = symbol.find("name");
    jsonrpc::Value const* kind = symbol.find("kind");
    REQUIRE(name != nullptr);
    REQUIRE(name->is_string());
    REQUIRE(kind != nullptr);
    REQUIRE(kind->is_int());
    std::string out = name->as_string() + "/" + std::to_string(int(kind->as_int())) + "/";
    jsonrpc::Value const* selection = symbol.find("selectionRange");
    REQUIRE(selection != nullptr);
    REQUIRE(selection->is_object());
    jsonrpc::Value const* start = selection->find("start");
    jsonrpc::Value const* end   = selection->find("end");
    REQUIRE(start != nullptr);
    REQUIRE(end != nullptr);
    out += std::to_string(int(start->find("line")->as_int())) + ":" +
           std::to_string(int(start->find("character")->as_int())) + "-" +
           std::to_string(int(end->find("line")->as_int())) + ":" +
           std::to_string(int(end->find("character")->as_int()));
    // the range of the symbol is the whole of it (the statement that defines it, the body of a
    // `def` / `class` included) and its selection range is the word inside that range
    jsonrpc::Value const* range = symbol.find("range");
    REQUIRE(range != nullptr);
    REQUIRE(range->is_object());
    REQUIRE(range->find("start") != nullptr);
    REQUIRE(range->find("end") != nullptr);
    out += "/" + std::to_string(int(range->find("start")->find("line")->as_int())) + ":" +
           std::to_string(int(range->find("start")->find("character")->as_int())) + "-" +
           std::to_string(int(range->find("end")->find("line")->as_int())) + ":" +
           std::to_string(int(range->find("end")->find("character")->as_int()));
    jsonrpc::Value const* children = symbol.find("children");
    if (children != nullptr && children->is_array() && !children->as_array().empty()) {
        out += " (";
        bool first = true;
        for (jsonrpc::Value const& child: children->as_array()) {
            if (!first) {
                out += " ";
            }
            first = false;
            out += symbol_text(child);
        }
        out += ")";
    }
    return out;
}

// the outline of a document, "" when the server answered nothing
std::string outline_of(DocumentStore& store, std::string const& uri) {
    jsonrpc::Object params;
    params.emplace_back("textDocument",
                        jsonrpc::Value(jsonrpc::Object{{"uri", jsonrpc::Value(uri)}}));
    jsonrpc::Value result = document_symbol(store, jsonrpc::Value(std::move(params)));
    if (result.is_null()) {
        return std::string();
    }
    REQUIRE(result.is_array());
    std::string out;
    for (jsonrpc::Value const& symbol: result.as_array()) {
        if (!out.empty()) {
            out += " ";
        }
        out += symbol_text(symbol);
    }
    return out;
}

// the highlights of `line:character` of a document, as "line:char-line:char:kind" in the order
// the server answered them, "" when the answer is null
std::string highlights_of(DocumentStore& store, std::string const& uri, int line, int character) {
    jsonrpc::Value params = navigation_params(uri, line, character);
    jsonrpc::Value result = document_highlight(store, std::move(params));
    if (result.is_null()) {
        return std::string();
    }
    REQUIRE(result.is_array());
    std::string out;
    for (jsonrpc::Value const& highlight: result.as_array()) {
        REQUIRE(highlight.is_object());
        jsonrpc::Value const* range = highlight.find("range");
        jsonrpc::Value const* kind  = highlight.find("kind");
        REQUIRE(range != nullptr);
        REQUIRE(range->is_object());
        REQUIRE(kind != nullptr);
        REQUIRE(kind->is_int());
        if (!out.empty()) {
            out += " ";
        }
        out += diagnostic_range(highlight);
        out += ":";
        out += std::to_string(int(kind->as_int()));
    }
    return out;
}

}  // namespace

TEST_CASE("LSP_Document_Symbol") {
    DocumentStore store;
    std::string const uri("file:///lsp_outline/main.py");
    //   0: value = 1
    //   1: total = value + 2
    //   2: class Point:
    //   3:     x = 0
    //   4:
    //   5:     def move(self, dx: int) -> int:
    //   6:         return self.x + dx
    //   7:
    //   8:
    //   9: def main() -> int:
    //  10:     inner = 1
    //  11:     return inner
    store.open(String(uri.c_str()), "value = 1\n"
                    "total = value + 2\n"
                    "class Point:\n"
                    "    x = 0\n"
                    "\n"
                    "    def move(self, dx: int) -> int:\n"
                    "        return self.x + dx\n"
                    "\n"
                    "\n"
                    "def main() -> int:\n"
                    "    inner = 1\n"
                    "    return inner\n",
               1);
    // the definitions of the module body, in the order of the source: the members of the class
    // right after the class itself, the definitions of the body of `main` as its children
    REQUIRE(outline_of(store, "file:///lsp_outline/main.py") ==
            // the range of a symbol is the whole of it, its selection range its word: the range of
            // a `def` / `class` reaches the end of its body, the range of a variable is the
            // statement that binds it
            "value/13/0:0-0:5/0:0-0:9 "
            "total/13/1:0-1:5/1:0-1:17 "
            "Point/5/2:6-2:11/2:0-6:26 (x/13/3:4-3:5/3:4-3:9 move/12/5:8-5:12/5:4-6:26) "
            "main/12/9:4-9:8/9:0-11:16 (inner/13/10:4-10:9/10:4-10:13)");
    // the bodies of the functions are read one level deep and no deeper: `inner` of `main` is a
    // child of `main`, and a definition of a function nested in it would not be indexed
    store.open(String(uri.c_str()), "def outer():\n"
                    "    def inner():\n"
                    "        def deeper():\n"
                    "            pass\n"
                    "        return inner\n"
                    "    return outer\n",
               1);
    REQUIRE(outline_of(store, "file:///lsp_outline/main.py") ==
            "outer/12/0:4-0:9/0:0-5:16 (inner/12/1:8-1:13/1:4-4:20)");
    // an import is a symbol of its own, and the name it binds is the one it is imported as
    store.open(String(uri.c_str()), "import os\nfrom os import path as p\n", 1);
    REQUIRE(outline_of(store, "file:///lsp_outline/main.py") ==
            "os/15/0:7-0:9/0:0-0:9 p/15/1:23-1:24/1:0-1:24");
    // a document with no definition of its own has no symbol to answer
    store.open(String(uri.c_str()), "print(1)\n", 1);
    REQUIRE(outline_of(store, "file:///lsp_outline/main.py").empty());
    // a document that is not open has none either
    REQUIRE(outline_of(store, "file:///lsp_outline/other.py").empty());
}

TEST_CASE("LSP_Document_Symbol_Unicode") {
    // the columns of the answer are UTF-16 code units: a "é" is 2 bytes and 1 code unit, a "漢"
    // is 3 bytes and 1 code unit, an emoji is 4 bytes and 2 (a surrogate pair)
    DocumentStore store;
    std::string const uri("file:///lsp_outline/uni.py");
    store.open(String(uri.c_str()), "naïve = 1\n漢字 = naïve + 1\n", 1);
    // `naïve` of line 0 is 6 bytes and 5 code units wide; `漢字` of line 1 starts at the byte 6,
    // which is the code unit 0 of that line, and is 6 bytes and 2 code units wide
    REQUIRE(outline_of(store, "file:///lsp_outline/uni.py") ==
            "naïve/13/0:0-0:5/0:0-0:9 漢字/13/1:0-1:2/1:0-1:14");
}

TEST_CASE("LSP_Document_Highlight") {
    DocumentStore store;
    std::string const uri("file:///lsp_highlight/main.py");
    //   0: value = 1
    //   1: total = value + 2
    //   2:
    //   3:
    //   4: def main() -> int:
    //   5:     return value + total
    //   6:
    //   7:
    //   8: main()
    store.open(String(uri.c_str()), "value = 1\n"
                    "total = value + 2\n"
                    "\n"
                    "\n"
                    "def main() -> int:\n"
                    "    return value + total\n"
                    "\n"
                    "\n"
                    "main()\n",
               1);
    // the target of the assignment is a write (2), the use of it a read (1)
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 0, 0) ==
            "0:0-0:5:2 1:8-1:13:1 5:11-5:16:1");
    // the word under the cursor is answered first, then the rest of the document
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 1, 9) ==
            "1:8-1:13:1 0:0-0:5:2 5:11-5:16:1");
    // the call of the name of a `def` is a read of it, and the name of the `def` is the
    // declaration itself (3): a cursor on either highlights both
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 8, 0) == "8:0-8:4:1 4:4-4:8:3");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 4, 5) == "4:4-4:8:3 8:0-8:4:1");
    // a name a scope of its own binds is not a highlight of the module name it shadows: the
    // module level `value` is the target of the assignment and the reads of it that are not the
    // local of `f`
    store.open(String(uri.c_str()), "value = 1\n"
                    "def f():\n"
                    "    value = 2\n"
                    "    return value\n",
               1);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 0, 0) == "0:0-0:5:2");
    // and a cursor on the local highlights the words of that function only, never the module name
    // it shadows: the target of the local is a write, the use of it a read
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 2, 4) == "2:4-2:9:2 3:11-3:16:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 3, 11) ==
            "3:11-3:16:1 2:4-2:9:2");
    // a parameter is a word of the line of its `def`: a cursor on it highlights the parameter and
    // the uses of it in that function, and the parameter of another definition is not one of them.
    // The parameter is bound by the definition that takes it, so its word is a write (2)
    store.open(String(uri.c_str()), "name = \"a\"\n"
                    "def f(name):\n"
                    "    return name\n"
                    "def g(other):\n"
                    "    return other\n",
               1);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 1, 7) == "1:6-1:10:2 2:11-2:15:1");
    // the use of a parameter is a read of it, and the word of the parameter is a highlight of it
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 2, 11) ==
            "2:11-2:15:1 1:6-1:10:2");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 3, 7) == "3:6-3:11:2 4:11-4:16:1");
    // the attribute of `pt.x` is a word of the source too: a read on a load, a write on a store.
    // It is a word of the attribute, not of the name `x`: under the word of the attribute only
    store.open(String(uri.c_str()), "pt = Point()\npt.x = 1\nprint(pt.x)\n", 1);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 1, 3) == "1:3-1:4:2 2:9-2:10:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 2, 9) == "2:9-2:10:1 1:3-1:4:2");
    // a document that is not open, a position outside it and a word with no highlight have none
    REQUIRE(highlights_of(store, "file:///lsp_highlight/other.py", 0, 0).empty());
    REQUIRE(highlights_of(store, "file:///lsp_highlight/main.py", 99, 0).empty());
}

TEST_CASE("LSP_Document_Highlight_Binding") {
    DocumentStore store;
    std::string const uri("file:///lsp_highlight/binding.py");
    //   0: name = 0
    //   1: for name in xs:
    //   2:     with open(f) as name:
    //   3:         if (y := name):
    //   4:             a, name = 1, 2
    //   5:     name += 1
    //   6: count: int = name
    store.open(String(uri.c_str()), "name = 0\n"
                    "for name in xs:\n"
                    "    with open(f) as name:\n"
                    "        if (y := name):\n"
                    "            a, name = 1, 2\n"
                    "    name += 1\n"
                    "count: int = name\n",
               1);
    // every target of the module is a write (2) whatever the statement it is the target of: a
    // `for`, a `with ... as`, a tuple target, an `AugAssign`, an `AnnAssign`; the walrus of a
    // `LoadStore` context is a write, and the name it reads is a read
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 0, 0) ==
            "0:0-0:4:2 1:4-1:8:2 2:20-2:24:2 3:17-3:21:1 4:15-4:19:2 5:4-5:8:2 6:13-6:17:1");
    // the read of the walrus is a read of the name of the module, and the annotation of an
    // `AnnAssign` is not a target of it
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 6, 9) == "6:7-6:10:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 3, 12) == "3:12-3:13:2");
    // the attribute of `self.name` is a word of the attribute, not of the parameter of the method:
    // under the word of the parameter, only the parameter and the uses of it in the method
    store.open(String(uri.c_str()), "class C:\n"
                    "    def m(self, name):\n"
                    "        self.name = name\n"
                    "        return self.name\n",
               1);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 2, 9) ==
            "2:8-2:12:1 1:10-1:14:2 1:16-1:20:2 3:15-3:19:1");
    // the target of the `with ... as` of the module and the read of the walrus: the two are the
    // words of the module level `name`. The parameter of the method is not one of them (it is the
    // write of its own binding, see the case above), and the attribute of `self.name` is not
    // either: it is a word of the attribute
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 2, 14) ==
            "2:13-2:17:2 3:20-3:24:1");
    // the read of the parameter, the words of the parameters of the method (both are writes: a
    // parameter is bound by the definition that takes it) and the parameter itself last: the word
    // under the cursor keeps the kind the walk gave to that range, and the walk read the use of
    // the parameter of that line as a read
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 3, 16) ==
            "3:15-3:19:1 1:10-1:14:2 1:16-1:20:2 2:8-2:12:1");
    // an attribute cursor answers the attributes of its word alone: the module level `name` the
    // value side of `self.name = name` reads is not one of them, nor is its target
    //   0: name = "a"
    //   1: class P:
    //   2:     def __init__(self):
    //   3:         self.name = name
    store.open(String(uri.c_str()), "name = \"a\"\n"
                    "class P:\n"
                    "    def __init__(self):\n"
                    "        self.name = name\n",
               1);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 3, 14) == "3:13-3:17:2");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/binding.py", 0, 0) ==
            "0:0-0:4:2 3:20-3:24:1");
}

TEST_CASE("LSP_Document_Highlight_Scopes") {
    DocumentStore store;
    std::string const uri("file:///lsp_highlight/scopes.py");
    //   0: count = 0
    //   1: def bump():
    //   2:     global count
    //   3:     count = count + 1
    //   4: def outer():
    //   5:     v = 1
    //   6:     def inner():
    //   7:         return v
    //   8: squares = [v for v in range(3)]
    //   9: print(count, v)
    //  10: class K:
    //  11:     count = 5
    //  12:     def m(self):
    //  13:         return count
    store.open(String(uri.c_str()), "count = 0\n"
                    "def bump():\n"
                    "    global count\n"
                    "    count = count + 1\n"
                    "def outer():\n"
                    "    v = 1\n"
                    "    def inner():\n"
                    "        return v\n"
                    "squares = [v for v in range(3)]\n"
                    "print(count, v)\n"
                    "class K:\n"
                    "    count = 5\n"
                    "    def m(self):\n"
                    "        return count\n",
               1);
    // a `global` name is the module level binding of its word, whatever the scope it is written
    // in: the module binding, the target of the assignment and the read of it, and the read of the
    // module level `count` of the method of `K`
    // module level `count` of the method of `K`. The word of the `global` statement is a write of
    // that binding too
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 0, 0) ==
            "0:0-0:5:2 2:11-2:16:2 3:4-3:9:2 3:12-3:17:1 9:6-9:11:1 13:15-13:20:1");
    // the target of the assignment of `bump` and the read of it: both are words of the module
    // level `count` the `global` statement declares
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 3, 5) ==
            "3:4-3:9:2 0:0-0:5:2 2:11-2:16:2 3:12-3:17:1 9:6-9:11:1 13:15-13:20:1");
    // the word of the `global` statement is a cursor of its own: the module binding it names
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 2, 12) ==
            "2:11-2:16:2 0:0-0:5:2 3:4-3:9:2 3:12-3:17:1 9:6-9:11:1 13:15-13:20:1");
    // the local of `outer`: a closure reads it from `inner`, the comprehension variable of the
    // list comprehension and the module level `v` of `print` are not it
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 5, 4) == "5:4-5:5:2 7:15-7:16:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 7, 15) ==
            "7:15-7:16:1 5:4-5:5:2");
    // a module level name bound nowhere at module level is not the local of `outer` nor the
    // variable of the comprehension: the read of it in `print` is its own, and it is a word of
    // the module level binding of the name (the module binds it, the name is not bound anywhere)
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 9, 6) ==
            "9:6-9:11:1 0:0-0:5:2 2:11-2:16:2 3:4-3:9:2 3:12-3:17:1 13:15-13:20:1");
    // the variable of the comprehension is its own scope: the element reads it and the target of
    // its `for` writes it, and neither is the local `v` of `outer` nor the module level `v`
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 8, 11) ==
            "8:11-8:12:1 8:17-8:18:2");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 8, 17) ==
            "8:17-8:18:2 8:11-8:12:1");
    // a class body is its own scope: the name it binds is not the module name of the same word,
    // and the method of the class reads the module level name, not the one of the class body
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 11, 4) == "11:4-11:9:2");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/scopes.py", 13, 15) ==
            "13:15-13:20:1 0:0-0:5:2 2:11-2:16:2 3:4-3:9:2 3:12-3:17:1 9:6-9:11:1");
}

TEST_CASE("LSP_Document_Highlight_Definitions") {
    DocumentStore store;
    std::string const uri("file:///lsp_highlight/defs.py");
    //   0: def outer():
    //   1:     total = 0
    //   2:     def inc():
    //   3:         nonlocal total
    //   4:         total = total + 1
    //   5:         return total
    //   6:     def inner():
    //   7:         return inc()
    //   8:     return inner()
    //   9: class Box:
    //  10:     pass
    //  11: b = Box()
    //  12: if b:
    //  13:     def late():
    //  14:         return 2
    //  15: late()
    store.open(String(uri.c_str()), "def outer():\n"
                    "    total = 0\n"
                    "    def inc():\n"
                    "        nonlocal total\n"
                    "        total = total + 1\n"
                    "        return total\n"
                    "    def inner():\n"
                    "        return inc()\n"
                    "    return inner()\n"
                    "class Box:\n"
                    "    pass\n"
                    "b = Box()\n"
                    "if b:\n"
                    "    def late():\n"
                    "        return 2\n"
                    "late()\n",
               1);
    // a nested `def` is bound in the function it is written in: its name is the declaration (3)
    // of the call another nested function makes of it, from either end
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 2, 8) == "2:8-2:11:3 7:15-7:18:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 7, 15) == "7:15-7:18:1 2:8-2:11:3");
    // a `class` name and the call of it
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 9, 6) == "9:6-9:9:3 11:4-11:7:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 11, 4) == "11:4-11:7:1 9:6-9:9:3");
    // a `def` under an `if` of the module is a module level binding too
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 15, 0) ==
            "15:0-15:4:1 13:8-13:12:3");
    // a `nonlocal` name is the local of the function around that binds it: the target of
    // `outer`, the `nonlocal` word and the uses in `inc` are one binding, from every word of it
    std::string const total = "1:4-1:9:2 3:17-3:22:2 4:8-4:13:2 4:16-4:21:1 5:15-5:20:1";
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 1, 4) == total);
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 4, 8) ==
            "4:8-4:13:2 1:4-1:9:2 3:17-3:22:2 4:16-4:21:1 5:15-5:20:1");
    REQUIRE(highlights_of(store, "file:///lsp_highlight/defs.py", 3, 18) ==
            "3:17-3:22:2 1:4-1:9:2 4:8-4:13:2 4:16-4:21:1 5:15-5:20:1");
}
