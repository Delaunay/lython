#pragma once

//
// JSON: python's json module without an interpreter
//
//  * strings: the escaping of python's encode_basestring / encode_basestring_ascii and the
//    unescaping of its scanstring (with its error messages and positions)
//  * numbers: python's float repr, the JSON text of the special floats (NaN, Infinity)
//  * `Writer`: the layout of python's JSONEncoder (indent, separators)
//  * `Parser<Builder>` (parser.h): python's scanner, building its values through a Builder (the
//    VM builds python objects, `Value` builds a C++ document)
//  * `Value`: a JSON document as C++ values, parse() / dump() with python's options
//
// The text is UTF-8; the positions of the errors are byte offsets (python counts characters:
// the binding converts them). Lone surrogates encoded in 3 bytes (WTF-8, how the VM stores
// '\ud800') are escaped and decoded like python's.
//

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace lython {
namespace json {

// An error of the scanner: python's JSONDecodeError message ("Expecting value") and the byte
// offset in the document. `recursion`: the document nests too deeply (python's RecursionError)
struct Error {
    std::string message;
    std::size_t pos       = 0;
    bool        recursion = false;
};

// true when the C stack of the current thread is about to run out: the parser recurses once per
// nested container, a document nested deeper than the stack allows is a recursion error (a
// debug or sanitizer build has large frames, a fixed depth limit is not enough)
bool stack_exhausted();

// what parse() throws
struct ParseError: public std::runtime_error {
    ParseError(Error err);

    Error       error;
    std::size_t lineno = 1;  // python's lineno / colno (bytes)
    std::size_t colno  = 1;
};

// Strings
// -------

// the JSON string of text with its quotes (python's encode_basestring_ascii when ensure_ascii:
// \uXXXX for every non ASCII character, surrogate pairs above U+FFFF)
void        encode_string(std::string& out, std::string_view text, bool ensure_ascii);
std::string encode_string(std::string_view text, bool ensure_ascii);

// python's scanstring: `begin` is the index after the opening quote, `end` the index after the
// closing one. Strict: no control character (< 0x20) in the string
bool scan_string(std::string_view doc, std::size_t begin, bool strict, std::string& out, std::size_t& end,
                 Error& err);

// JSON whitespace (' ', \t, \n, \r) from pos
std::size_t skip_whitespace(std::string_view doc, std::size_t pos);

// Numbers
// -------

// python's repr of a float (the shortest text that round trips): 1.0, 1e-05, 1e+16, inf, nan
std::string float_repr(double value);
// the JSON text of a float: its repr, NaN / Infinity / -Infinity for the special ones (false
// for them when !allow_nan)
bool float_text(double value, bool allow_nan, std::string& out);

// Layout
// ------

// the options of python's JSONEncoder
struct Format {
    bool        pretty = false;  // indent is not None: newlines and indent
    std::string indent;          // the indent of one level (' ' * n for an int indent)
    std::string item_separator = ", ";
    std::string key_separator  = ": ";
    bool        ensure_ascii   = true;
    bool        allow_nan      = true;
    bool        sort_keys      = false;

    // python's defaults with an indent: separators (',', ': ')
    static Format indented(std::string indent);

    // the compact layout: no spaces around the separators (one line, the framing of a message)
    static Format compact();
};

// Writes the text of python's encoder: begin / end of the non empty containers (the empty ones
// are written as [] and {} by empty()), item() before each value of an array, key() for each
// member of an object
class Writer {
  public:
    explicit Writer(Format const& format): format(format) {}

    void begin(char open);
    void end(char close);
    void empty(char open) {
        out += open;
        out += char(open + 2);  // [] {}
    }
    void item();
    void key(std::string_view text);  // a string key
    void key_raw(std::string_view text);  // an already escaped key (with its quotes)

    void null() { out += "null"; }
    void boolean(bool value) { out += value ? "true" : "false"; }
    void raw(std::string_view text) { out += text; }
    void string(std::string_view text) { encode_string(out, text, format.ensure_ascii); }
    // false when the float is not allowed (allow_nan)
    bool real(double value);

    Format const& format;
    std::string   out;

  private:
    void newline();

    std::vector<bool> first_;
};

// Document
// --------

class Value;
using Array  = std::vector<Value>;
// the members of an object, in document order. `find` is the lookup of the last member of a
// name: a document may repeat a key, the last one is the value of the protocol
using Object = std::vector<std::pair<std::string, Value>>;

class Value {
  public:
    using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

    Value(): data(nullptr) {}
    Value(std::nullptr_t): data(nullptr) {}
    Value(bool v): data(v) {}
    Value(int v): data(int64_t(v)) {}
    Value(int64_t v): data(v) {}
    Value(double v): data(v) {}
    Value(const char* v): data(std::string(v)) {}
    Value(std::string v): data(std::move(v)) {}
    Value(Array v): data(std::move(v)) {}
    Value(Object v): data(std::move(v)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_float() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array() const { return std::holds_alternative<Array>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }

    bool               as_bool() const { return std::get<bool>(data); }
    int64_t            as_int() const { return std::get<int64_t>(data); }
    double             as_float() const { return is_int() ? double(as_int()) : std::get<double>(data); }
    std::string const& as_string() const { return std::get<std::string>(data); }
    Array const&       as_array() const { return std::get<Array>(data); }
    Array&             as_array() { return std::get<Array>(data); }
    Object const&      as_object() const { return std::get<Object>(data); }
    Object&            as_object() { return std::get<Object>(data); }

    // the value of the last member named key of an object, null when there is none
    Value const* find(std::string_view key) const;

    // the members of an object named key, in document order (an array or a scalar has none)
    Array members(std::string_view key) const;

    bool operator==(Value const& other) const { return data == other.data; }
    bool operator!=(Value const& other) const { return !(*this == other); }

    Storage data;
};

// python's json.loads (strict: no control characters in the strings); integers too large for
// int64 are floats. Throws ParseError
Value parse(std::string_view text, bool strict = true);
// python's json.dumps; throws std::invalid_argument for a NaN / infinity when !allow_nan
std::string dump(Value const& value, Format const& format = Format());

}  // namespace json
}  // namespace lython
