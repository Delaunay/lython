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
// The complexity is 1 + the number of decision points of the function:
//
//   construct                                  counts
//   -----------------------------------------  ------------------------------------------
//   `if`                                       1 per If node; an `elif` is the nested If of
//                                              the orelse, so it counts once, on its own
//   `while`, `for`, `async for`                1 each
//   `with`, `async with`                       1 each (the context manager may raise)
//   each `except` handler of a `try`           1 (`try:` itself is 0, so a bare try costs 0)
//   each `case` of a `match`                   1, except a wildcard (`case _`, `case *_`)
//   the guard of a `case ... if ...`           1
//   `and` / `or`                               the operands beyond the first (n - 1)
//   conditional expression (`a if c else b`)   1
//   a comprehension                            1 per `for` clause and per `if` clause
//   `assert`                                   1 (radon's rule; mccabe's is 0)
//   an `else:` of a loop or of a `try`         0
//
// The rank follows radon's: A 1-5, B 6-10, C 11-20, D 21-30, E 31-40, F 41 and above.
// The length is the number of statements of the body (the docstring is already removed from
// the body by the parser, it does not count).
//

#include "dtypes.h"

namespace lython {

struct Module;

struct FunctionComplexity {
    // the qualified name: `f`, `C.f`, `mod.C.f`, `<lambda>` for a lambda
    String name;
    // the file the module was parsed from
    String file;
    // the line of the `def` / `lambda`
    int  lineno = -1;
    // 1 + the decision points of the body
    int  complexity = 1;
    // the statements of the body (the docstring does not count)
    int  statements = 0;
    // the maximum nesting depth of the body (a statement of the body is at depth 1)
    int  depth = 0;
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