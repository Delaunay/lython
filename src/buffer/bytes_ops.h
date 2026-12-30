#pragma once

//
// The algorithms of python's bytes / bytearray methods on byte strings (CPython 3.12
// semantics: ASCII only case and class tests, the same results for the corner cases).
//
// The functions read `std::string_view`s and return new strings or views into their input.
// The start / end arguments are python's (negative from the end, clamped, see adjust_indices).
//

#include "buffer/buffer.h"

#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

// MSVC's <ctype.h> defines isascii as a macro (__isascii), which breaks ops::isascii: <cctype>
// is included above so that no later include defines it again (include guard)
#ifdef isascii
#    undef isascii
#endif

namespace lython {
namespace buffer {
namespace ops {

using Bytes = std::string_view;

constexpr int64_t no_end = INT64_MAX;  // the default end of the search methods

// Search
// ------
// -1 when not found
int64_t find(Bytes s, Bytes sub, int64_t start = 0, int64_t end = no_end);
int64_t rfind(Bytes s, Bytes sub, int64_t start = 0, int64_t end = no_end);
int64_t count(Bytes s, Bytes sub, int64_t start = 0, int64_t end = no_end);
bool    startswith(Bytes s, Bytes prefix, int64_t start = 0, int64_t end = no_end);
bool    endswith(Bytes s, Bytes suffix, int64_t start = 0, int64_t end = no_end);

// Split / join
// ------------
// sep null: runs of ASCII whitespace; maxsplit < 0: no limit. ValueError "empty separator"
std::vector<Bytes> split(Bytes s, Bytes const* sep, int64_t maxsplit = -1);
std::vector<Bytes> rsplit(Bytes s, Bytes const* sep, int64_t maxsplit = -1);
std::vector<Bytes> splitlines(Bytes s, bool keepends = false);
// {before, sep, after}; found is false when sep is not in s (partition: {s, "", ""},
// rpartition: {"", "", s}). ValueError "empty separator"
std::array<Bytes, 3> partition(Bytes s, Bytes sep, bool& found);
std::array<Bytes, 3> rpartition(Bytes s, Bytes sep, bool& found);
std::string          join(Bytes sep, std::vector<Bytes> const& parts);

// Transformations
// ---------------
std::string replace(Bytes s, Bytes old, Bytes rep, int64_t count = -1);
// chars null: ASCII whitespace
Bytes       strip(Bytes s, Bytes const* chars = nullptr);
Bytes       lstrip(Bytes s, Bytes const* chars = nullptr);
Bytes       rstrip(Bytes s, Bytes const* chars = nullptr);
Bytes       removeprefix(Bytes s, Bytes prefix);
Bytes       removesuffix(Bytes s, Bytes suffix);
std::string upper(Bytes s);
std::string lower(Bytes s);
std::string swapcase(Bytes s);
std::string capitalize(Bytes s);
std::string title(Bytes s);
std::string center(Bytes s, int64_t width, char fill = ' ');
std::string ljust(Bytes s, int64_t width, char fill = ' ');
std::string rjust(Bytes s, int64_t width, char fill = ' ');
std::string zfill(Bytes s, int64_t width);
std::string expandtabs(Bytes s, int64_t tabsize = 8);
// s * n (n <= 0: empty), OverflowError when too large
std::string repeat(Bytes s, int64_t n);
// table: 256 bytes or null (no mapping, only the deletion). ValueError "translation table must
// be 256 characters long"
std::string translate(Bytes s, Bytes const* table, Bytes deletechars = {});
// ValueError "maketrans arguments must have same length"
std::string maketrans(Bytes from, Bytes to);

// Classification (ASCII)
// ----------------------
bool isalnum(Bytes s);
bool isalpha(Bytes s);
bool isascii(Bytes s);
bool isdigit(Bytes s);
bool islower(Bytes s);
bool isupper(Bytes s);
bool isspace(Bytes s);
bool istitle(Bytes s);
bool is_space(char c);  // ASCII whitespace: space \t \n \r \x0b \x0c

// Text
// ----
// python's hex(sep, bytes_per_sep): sep is empty or one ASCII character, the groups are
// counted from the right when bytes_per_sep > 0, from the left when < 0
std::string hex(Bytes s, std::string_view sep = {}, int64_t bytes_per_sep = 1);
// bytes.fromhex: ASCII whitespace between the pairs is ignored. ValueError
// "non-hexadecimal number found in fromhex() arg at position N"
std::string fromhex(std::string_view text);
// the repr of a bytes: b'...', with python's choice of quotes and escapes. bytearray: the
// b'...' inside bytearray(...), where python always escapes the single quotes
std::string repr(Bytes s, bool bytearray = false);

}  // namespace ops
}  // namespace buffer
}  // namespace lython
