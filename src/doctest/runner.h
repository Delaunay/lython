#pragma once

//
// The doctests of a source, run
//
// `extract.h` turns a source into records; this turns those records into results: the examples of
// a block are compiled and run by the register VM (rvm/compiler.h, rvm/vm.h) in the namespace of
// the module they come from, their output is compared with what they expect, and a mismatch is a
// failure with the example, the expected output, the actual one and a unified diff of the two.
//
// An example is compiled like the code of exec() (`CompileMode::Single` so that the value of an
// expression statement goes to sys.displayhook, `namespace_scope` so that the names it reads and
// writes are the ones of the namespace it is given), and runs in that namespace: the examples of
// a docstring are one REPL session, the second one sees the assignment of the first.
//
// `collect_doctests` finds the blocks of the files and of the directories given (the `>>>` of a
// python source, the `>>>` blocks of a .rst / .md file); the standard library is never doctested.
//

#include "ast/nodes.h"
#include "diagnostics.h"
#include "dtypes.h"
#include "doctest/extract.h"
#include "sema/bindings.h"

#include <cstddef>
#include <string>
#include <vector>

namespace lython {

namespace rvm {
struct VM;
struct Dict;
}  // namespace rvm

class AbstractLexer;

// the records of the extraction and of the results use the allocator of the project
// (dtypes.h), like the rest of the language
template <typename V>
using DoctestList = Array<V>;

// one example that did not do what it said
struct DoctestFailure {
    enum class Kind
    {
        Output,        // the output of the example is not the one it expects
        Exception,     // the example raised nothing, or another exception than the one expected
        SyntaxError,   // the example does not compile
    };

    // "mod.py::mod.Class.method[doctest]", "docs/x.rst[doctest:42]"
    std::string id;
    // 1-based line of the `>>>` inside `id`'s file
    int         example_line = 0;
    // the source of the example (the `>>>` / `...` prompts stripped) and its expected output
    std::string source, want, got;
    Kind        kind = Kind::Output;
    // a unified diff of `want` and `got` (`-` the expected lines, `+` the actual ones), only
    // when `kind` is Output
    std::string diff;
    // Kind::Exception: the last line of the traceback of what happened instead — the exception
    // that was raised when none was expected, the one that does not match when another one was
    // expected, or "no exception was raised" when the example raised nothing
    std::string exception;
};

// what one block did
struct DoctestResult {
    std::size_t          attempted = 0;  // the examples that were run (the +SKIP ones are not)
    std::size_t          skipped   = 0;  // the examples marked `# doctest: +SKIP`
    // the number of failures (DoctestResult::failures.size())
    std::size_t failed() const { return failures.size(); }
    DoctestList<DoctestFailure> failures;
};

struct DoctestRunnerOptions {
    // the directives of the block are added to these ones (a `--doctest-option +ELLIPSIS` on
    // the command line, python's doctest module globals)
    DoctestDirective directives;
};

// The diagnostics of the examples of one block, checked by sema against the bindings of the
// module the examples run in: every example is parsed and analysed in its own analyser seeded
// from those bindings, so a name keeps the type the module gave it in every example. The names
// an example binds are the ones the next example of the block reads (the examples of a docstring
// are one session, at run time as well as for sema); a name the module binds keeps the type of
// the module, so a doctest may not rebind a name of the module with another type.
//
// `module` is the module the block was read from: its bindings are the ones the examples are
// checked against, and its source is the one the records name (they are reported at the line of
// the `>>>` of their example, inside it).
//
// Each error is reported at the file of the module and at the line of the node of the example
// that made it (`Diagnostic::line_file`, `line` and `line_text`): the line of its `>>>`, or the
// line of the `...` continuation it is on. The records have no `anchor` (the node belongs to the
// snippet the example was analysed from, which is gone by then).
//
// `lexer` reads the source of the module: it prints the records of the module they are reported
// against (nullptr: the printer has no source line of its own).
Array<Diagnostic> check_doctest_block(DoctestBlock const& block, Module const& module,
                                      AbstractLexer* lexer = nullptr);

// Runs the examples of one block in its own namespace: the entries of `globals` are copied into a
// new dict (python's doctest makes a copy of the globals of the module it tests, so the examples
// never write into the module), that dict is the namespace the examples run in, and the examples
// share it: they are one session. Returns what ran and what failed.
//
// `vm.out` is swapped for a buffer for each example (the output of the example is compared, not
// printed) and restored afterwards.
DoctestResult run_doctest_block(rvm::VM& vm, DoctestBlock const& block, rvm::Dict* globals,
                                DoctestRunnerOptions const& options = {});

// The blocks of `paths`: a file is read as it is, a directory is walked recursively (the `*.py` /
// `*.ly` sources and the `*.rst` / `*.md` documents of it). A module the VM already provides
// (`rvm::provides_module`) and anything under the directory of the standard library are skipped.
//
// The id of a block is the test id of its examples: "mod.py::mod.Class.method[doctest]" for a
// docstring, "docs/x.rst[doctest:42]" for a text block (42 is the file line of its first `>>>`).
DoctestList<DoctestBlock> collect_doctests(std::vector<std::string> const& paths);

// The blocks of one file (see collect_doctests) and the blocks of the examples of one source text.
DoctestList<DoctestBlock> doctests_in_file(std::string const& path);
DoctestList<DoctestBlock> doctests_in_text(std::string const& filename, std::string const& text);

// Runs the doctests of one file: the file is read, its blocks are collected and every block runs
// in the namespace of `globals` (the globals of the module under test, or an empty one for a
// document). `vm.out` is left as it was.
DoctestResult run_doctest_file(rvm::VM& vm, rvm::Dict* globals, std::string const& path,
                               DoctestRunnerOptions const& options = {});

}  // namespace lython