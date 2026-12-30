#pragma once

//
// Cyclomatic (McCabe) complexity of every function of a module
//
//  * `function_complexity(mod, file)` walks the AST and returns one record per FunctionDef
//    (methods, nested functions and lambdas each on their own) and per lambda: the qualified
//    name (`mod.Class.method`), the location, the complexity, the length (statements) and the
//    maximum nesting depth of its body, and the rank ('A' to 'F', as radon does).
//  * The pass is independent of the CLI: `lython complexity` prints these records, a lint rule
//    could turn them into a warning.
//
// The complexity of a function is 1 + the number of decision points of its body:
//
//   construct                                  counts
//   -----------------------------------------  ------------------------------------------
//   `if`                                       1, and 1 per `elif`
//   `while`, `for`, `async for`                1 each
//   `with`, `async with`                       0 (radon does not count them either)
//   each `except` handler of a `try`           1 (`try:` itself is 0, a bare try costs 0)
//   each `case` of a `match`                   1, except a wildcard (`case _`, `case *_`)
//   the guard of a `case ... if ...`           1
//   `and` / `or`                               the operands beyond the first (n - 1)
//   conditional expression (`a if c else b`)   1
//   a comprehension                            1 per `for` clause and per `if` clause
//   `assert`                                   1 (radon's rule; mccabe's is 0)
//   the `else:` of a loop or of a `try`        0
//
// Every expression of a function is walked, not only the ones that sit directly in the test of
// an `if`: a `boolop` in a `return`, a conditional expression in an assignment, a comprehension
// or a lambda in a call argument all count for the function that holds them.
//
// A nested `def`, `class` or `lambda` is measured on its own: its body is not part of the
// complexity of the function that holds it. A lambda has no name of its own (python gives every
// lambda of a scope the name of that scope), so the records are `f` and `f.<lambda>`.
//
// The rank follows radon's: A 1-5, B 6-10, C 11-20, D 21-30, E 31-40, F 41 and above.
// The length is the number of statements of the body (the docstring is already removed from
// the body by the parser, it does not count).
//

#include "dtypes.h"

namespace lython {

struct Module;

// Not a reflected AST node: the header generator reflects every struct of src/ast and would
// then register `Complexity::boolop` as a member of `BoolOp` (the generated.cpp would not
// compile). The pass is declared in its own namespace, outside of the reflected one.
struct FunctionComplexity {
    // the qualified name: `f`, `C.f`, `mod.C.f` (the module name is the stem of the file the
    // module was parsed from), `<lambda>` for a lambda of the module and
    // `f.<lambda>` for a lambda of the function `f`
    String name;
    // the file the module was parsed from
    String file;
    // the line of the `def` / `lambda`
    int  lineno = -1;
    // 1 + the decision points of the body
    int  complexity = 1;
    // the statements of the body (the docstring does not count)
    int  statements = 0;
    // the maximum nesting depth of the body, counted from the function itself: the statements of
    // the body are at depth 1, the body of an `if` / `for` / `while` / `try` / `with` / `match`
    // written in them at depth 2, and so on. It does not depend on where the function is written:
    // the same body has the same depth in a module, in a class or in another function
    int  depth = 1;
    // `complexity_rank(complexity)`
    char rank = 'A';
};

// radon's rank of a complexity
inline char complexity_rank(int complexity) {
    if (complexity <= 5)
        return 'A';
    if (complexity <= 10)
        return 'B';
    if (complexity <= 20)
        return 'C';
    if (complexity <= 30)
        return 'D';
    if (complexity <= 40)
        return 'E';
    return 'F';
}

// one record per function and lambda of `mod`, in source order
Array<FunctionComplexity> function_complexity(Module const* mod, String const& file = "<input>");

}  // namespace lython