#pragma once

#include <ostream>

#include "ast/values/value.h"
#include "dtypes.h"
#include "utilities/bigint.h"

// Conversion between python literals as written in the source and their values.
//
// The lexer / parser decode literals (escapes, number bases, exponents)
// and the printers encode them back so the printed code is valid python.
namespace lython {

// `...`
struct _Ellipsis {
    bool operator==(_Ellipsis const&) const { return true; }
};

// imaginary literal `2j` (`1 + 2j` is a BinOp). The constant folding (comptime/fold.h) also
// makes complex constants with a real part: `real` is 0 for the parsed literals
struct Imaginary {
    float64 imag = 0;
    float64 real = 0;
    bool    operator==(Imaginary const& other) const { return imag == other.imag && real == other.real; }
};

// bytes literal `b"..."`, the data holds the decoded bytes
struct Bytes {
    String data;
    bool   operator==(Bytes const& other) const { return data == other.data; }
};

std::ostream& operator<<(std::ostream& out, _Ellipsis const& v);
std::ostream& operator<<(std::ostream& out, Imaginary const& v);
std::ostream& operator<<(std::ostream& out, Bytes const& v);

Value make_ellipsis();
Value make_imaginary(float64 imag);
// a complex constant (made by the constant folding, the parser only makes imaginary literals)
Value make_complex(float64 real, float64 imag);
Value make_bytes(String const& data);

// integer literal that does not fit in 64 bits
Value make_bigint(BigInt const& value);

// Strings
// -------

// Decode the escape sequences of a (non raw) string literal body.
// Unknown escapes are kept as is (like python), returns false on malformed escapes
bool unescape_string(String const& raw, String& out, String& error);

// Decode the escape sequences of a (non raw) bytes literal body.
// Only ASCII characters are allowed, \u \U \N are not escapes in bytes
bool unescape_bytes(String const& raw, String& out, String& error);

// python's repr() of bytes: b'...'
String bytes_repr(String const& data);

// Encode a value so it can be written between `quote`s.
// `fstring` also doubles the braces of the literal parts of a f-string
String escape_string(String const& value, char quote = '"', bool fstring = false);

// Pick a quote and encode a string value as a python literal
String quote_string(String const& value);

// Numbers
// -------

// remove the `_` separators from a number literal
String strip_number_separators(String const& text);

// int literal (decimal, 0x, 0o, 0b) to the smallest of int32, int64, uint64,
// BigInt when it does not fit in 64 bits
bool parse_int_literal(String const& text, Value& out, String& error);

bool parse_float_literal(String const& text, float64& out, String& error);

// python's repr() of a float: shortest round trip, `1.0`, `1e+20`, `1e-05`
String float_repr(float64 value);

}  // namespace lython
