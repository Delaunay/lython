#pragma once

//
// The table of the diagnostic codes and the level of each of them (docs/mode.rst).
//
// A diagnostic carries a stable code ("E-name-undefined", src/diagnostics.h) and the table gives
// that code a `Level`:
//
//  * `Core` -- what python also reports: an unknown name, an unknown attribute, an import that
//    cannot be resolved, a syntax error, an indentation error, a tab error, a recursion that went
//    too deep. Every mode reports them, `python` included
//  * `Type` -- the type diagnostics python's type checker also has: an incompatible assignment,
//    a call that is not callable or has the wrong arity, an operand that is not supported, a name
//    redeclared with another type, an index out of range, a value that cannot be unpacked, a
//    recursive definition. `python` does not report them, `gradual` and `lython` do
//  * `LythonOnly` -- the rules that are lython's own: the "one name, one type" rule, the
//    `-> T` of a generator meaning "yields T", the fixed width literal types. Only `lython`
//    reports them
//
// The level is the key the dial filters on (`diagnostic_allowed`, src/diagnostics.h): no
// `if (mode == ...)` in sema. A code the table does not know is `Core`: a diagnostic of a code
// that is not in the table is reported by every mode, so a new code cannot be silently dropped.
//

#include "dtypes.h"
#include "mode.h"

namespace lython {

// how strictly a diagnostic is reported (see above)
enum class Level : uint32_t {
    Core,
    Type,
    LythonOnly,
};

// the level of a code, `Core` for a code the table does not know
Level diagnostic_level(String const& code);

// the level of a code as the docs spell it ("core", "type", "lython-only")
char const* level_name(Level level);

// is a level reported by a mode? (`python` keeps Core, `gradual` adds Type, `lython` adds
// LythonOnly)
bool level_allowed(Level level, Mode mode);

// The table: one line per code, `X("the code", the level, "what it reports")`. It holds every
// code the parser and sema emit (src/sema/errors.h, src/parser/parsing_error.cpp) and the codes
// of the lython only rules. The tests check that no code is listed twice and that the level of
// each of them is the one the docs table gives
#define LYTHON_DIAGNOSTIC_CODES(X)                                                     \
    /* core: what python also reports */                                               \
    X("E-name-undefined", Level::Core, "a name that is not defined")                   \
    X("E-attr-undefined", Level::Core, "an attribute a type does not have")            \
    X("E-import-module-not-found", Level::Core, "an import that cannot be resolved")   \
    X("E-import-name-not-found", Level::Core, "a name an import does not export")      \
    X("E-syntax", Level::Core, "a syntax error")                                       \
    X("E-indentation", Level::Core, "an indentation error")                            \
    X("E-tab", Level::Core, "a tab error")                                             \
    X("E-recursion", Level::Core, "a module nested too deeply")                        \
    /* type: the type diagnostics python's type checker also has */                    \
    X("E-type-incompatible", Level::Type, "a value of a type that is not its own")     \
    X("E-type-not-callable", Level::Type, "a value that is called")                    \
    X("E-type-arity", Level::Type, "a call with the wrong number of arguments")        \
    X("E-type-unsupported-operand", Level::Type, "an operand an operator does not take") \
    X("E-type-redeclared", Level::Type, "a name annotated with two types")             \
    X("E-index-out-of-range", Level::Type, "an index a sequence does not have")        \
    X("E-value-unpack", Level::Type, "a value that cannot be unpacked")                \
    X("E-definition-recursive", Level::Type, "a definition that refers to itself")     \
    /* lython only: the rules that are lython's own */                                 \
    X("E-lython-redeclared", Level::LythonOnly, "the one name, one type rule")         \
    X("E-lython-generator-arrow", Level::LythonOnly, "the `-> T` of a generator")      \
    X("E-lython-fixed-width", Level::LythonOnly, "a fixed width literal type")

struct DiagnosticCodeEntry {
    String    code;
    Level     level;
    // what the code reports, as the docs table describes it
    const char* what;
};

// the table, in the order of LYTHON_DIAGNOSTIC_CODES
Array<DiagnosticCodeEntry> diagnostic_code_table();

}  // namespace lython