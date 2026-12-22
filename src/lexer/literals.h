#pragma once

#include <ostream>

#include "ast/values/value.h"
#include "dtypes.h"

// Conversion between python literals as written in the source and their values.
//
// The lexer / parser decode literals (escapes, number bases, exponents)
// and the printers encode them back so the printed code is valid python.
namespace lython {

// `...`
struct _Ellipsis {
    bool operator==(_Ellipsis const&) const { return true; }
};

// imaginary literal `2j` (there is no complex type yet, `1 + 2j` is a BinOp)
struct Imaginary {
    float64 imag = 0;
    bool    operator==(Imaginary const& other) const { return imag == other.imag; }
};

std::ostream& operator<<(std::ostream& out, _Ellipsis const& v);
std::ostream& operator<<(std::ostream& out, Imaginary const& v);

Value make_ellipsis();
Value make_imaginary(float64 imag);

// Strings
// -------

// Decode the escape sequences of a (non raw) string literal body.
// Unknown escapes are kept as is (like python), returns false on malformed escapes
bool unescape_string(String const& raw, String& out, String& error);

// Encode a value so it can be written between `quote`s.
// `fstring` also doubles the braces of the literal parts of a f-string
String escape_string(String const& value, char quote = '"', bool fstring = false);

// Pick a quote and encode a string value as a python literal
String quote_string(String const& value);

// Numbers
// -------

// remove the `_` separators from a number literal
String strip_number_separators(String const& text);

// int literal (decimal, 0x, 0o, 0b) to the smallest of int32, int64, uint64
bool parse_int_literal(String const& text, Value& out, String& error);

bool parse_float_literal(String const& text, float64& out, String& error);

// python's repr() of a float: shortest round trip, `1.0`, `1e+20`, `1e-05`
String float_repr(float64 value);

}  // namespace lython
