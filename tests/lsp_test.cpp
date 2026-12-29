// The language server protocol of `lython lsp`: the positions (LSP counts lines from 0 and
// columns in UTF-16 code units, lython counts lines from 1 and columns in bytes), the documents
// the server holds and `textDocument/hover`.

#include <catch2/catch_all.hpp>

#include "lsp/lsp.h"

#include "utilities/names.h"
#include "utilities/strings.h"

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

    // an emoji: two UTF-16 code units, four bytes
    std::string emoji = "\xf0\x9f\x98\x80y\n";
    REQUIRE(lsp_position({1, 4}, emoji, position));
    REQUIRE(position.character == 1);
    REQUIRE(lsp_position({1, 5}, emoji, position));
    REQUIRE(position.character == 2);
    REQUIRE(lython_position({0, 1}, emoji, location));
    REQUIRE(location.col == 4);
    REQUIRE(lython_position({0, 2}, emoji, location));
    REQUIRE(location.col == 5);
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

    // a name that is not bound: nothing
    REQUIRE(hover_value(store, 4, 0) == "```python\nint\n```");

    // a document that was never opened: nothing
    DocumentStore other;
    REQUIRE(hover_value(other, 0, 0).empty());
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