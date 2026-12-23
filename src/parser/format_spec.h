#pragma once

#include "dtypes.h"

namespace lython {

// Standard format specifier (format(), f-strings, str.format)
//
//  [[fill]align][sign]["z"]["#"]["0"][width][grouping]["." precision][type]
//
// https://docs.python.org/3/library/string.html#formatspec
struct FormatSpecifier {
    char     fill          = '\0';
    char     align         = '\0';  // < > = ^
    char     sign          = '\0';  // + - ' '
    char     zero_neg      = '\0';  // z
    char     alternate     = '\0';  // #
    char     pad           = '\0';  // 0
    bool     has_width     = false;
    uint64_t width         = 0;
    char     grouping      = '\0';  // , _
    bool     has_precision = false;
    uint64_t precision     = 0;
    char     type          = '\0';  // b c d o x X n e E f F g G % s

    bool   valid = false;
    String unparsed;  // the text that could not be parsed

    String __str__() const;
    String __repr__() const;

    static FormatSpecifier parse(String const& buffer);

    bool is_float() const;
    bool is_integer() const;
    bool is_undefined() const;
};
}  // namespace lython
