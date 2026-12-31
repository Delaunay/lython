// The language server protocol of `lython lsp`: the positions (LSP counts lines from 0 and
// columns in UTF-16 code units, lython counts lines from 1 and columns in bytes), the documents
// the server holds and `textDocument/hover`.

#include <catch2/catch_all.hpp>

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lsp/lsp.h"
#include "parser/parser.h"

#include "utilities/names.h"
#include "utilities/strings.h"

#include <sema/importlib.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if BUILD_POSIX
#include <unistd.h>
#endif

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
                                   ("lython-lsp-two-documents-" + std::to_string(getpid()) + "-" +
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