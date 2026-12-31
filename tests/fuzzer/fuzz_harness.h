#pragma once

//
// The fuzzer harness: generate a program, ask lython what it did with it, save what failed
// -----------------------------------------------------------------------------------------
//
//  * `generate_program` builds a program from a grammar rule with a seed: the same
//    (rule, seed, max_depth, budget) always gives the same program, and `Program::path`
//    is the decision path that replays it (`fuzzer -r <path>`)
//  * `analyse` runs the lexer, the parser and sema on it and returns the diagnostics
//    (the records of `src/diagnostics.h`, in source order: the parser's first, then sema's)
//  * `run` runs the program on the register VM and returns what it printed / raised
//  * `save_failure` writes the program and its decision path to a directory so the failure
//    can be reproduced by hand
//
// `Forest::forest()` is a process wide singleton (the rules are memoized by name): generate
// one program per `generate_program` call and never from two threads at the same time.
//
// The grammar (`libtest_fuzzer.h`) is not included here: its `Array` / `Str` aliases and its
// `String`, `Keyword`, `Optional`, `Pair` nodes clash with the ones of the AST. A caller that
// needs the grammar includes it as well and names its nodes `lython::grammar::...`.
//
#include <string>
#include <vector>

// the diagnostics of the harness (`Diagnostic`, `String`, `Array`)
#include "diagnostics.h"
#include "dtypes.h"

namespace lython {
namespace fuzz {

// a generated program and the decisions that made it
struct Program {
    String           code;
    std::vector<int> path;
    std::string      rule;
    unsigned int     seed = 0;
    // the generation limits the program was made with: a replay needs the same ones, the
    // generator takes its cheapest choices once it is exhausted (`fuzzer -d` / `-b`)
    int max_depth = 10;
    int budget    = 250;
};

// what lython did with a program
struct Outcome {
    // the program parsed (false: `diagnostics` holds the records of the parser)
    bool parsed = true;
    // the program ran (only meaningful after `run`)
    bool ran = false;
    // what print() wrote (after `run`)
    String output;
    // the diagnostics of the parser and of sema, in source order. The allocator of the project
    // (`Array`): the helpers of `src/diagnostics.h` (`has_blocking`, `count_blocking`) take it
    std::vector<Diagnostic, lython::Allocator<Diagnostic, lython::device::CPU>> diagnostics;
    // the formatted failure of the VM: the traceback, or the SyntaxError of the compiler
    // (`return` outside a function, ...) which stops the program before it starts
    String error;
    // the stable code of the first diagnostic ("E-name-undefined"), "" when there is none
    String code;
    // the line the first diagnostic points at, -1 when it has none
    int lineno = -1;
    // the message of the first diagnostic
    String message;
};

// the rule names `generate_program` knows (the same the `fuzzer` command line takes)
std::vector<String> const& rules();

// a program of `rule` for that seed: `max_depth` is the nesting the generator reaches before
// it only makes the cheapest choices, `budget` the number of tokens it writes before that
// (the defaults are the ones of the `fuzzer` command line: 10 and 250)
Program generate_program(String const& rule, unsigned seed, int max_depth = 10, int budget = 250);

// the same program again, from its decision path (`fuzzer -r <path>`). The decision path is
// only enough when the generation limits are the ones the program was generated with: the
// choices the generator makes depend on `exhausted()` (max_depth / budget), so a program
// saved with `-d` / `-b` must be replayed with the same ones.
Program replay_program(String const& rule, std::vector<int> const& path,
                       int max_depth = 10, int budget = 250);

// lexer + parser + sema: the diagnostics of the program, the parser's first (the module is
// not analysed when the parser found an error)
Outcome analyse(Program const& program);

// the same, on text that is not a generated program: a mutant of the mutation engine
// (tests/fuzzer/fuzz_mutate.cpp), a checked-in case read back from tests/fuzz/cases. The
// records are the same ones `analyse` copies (the parser's first, then sema's), the module is
// owned by the call and freed before it returns
Outcome analyse_text(String const& code);

// the register VM: what the program printed and what it raised (the module of `analyse` is
// parsed and analysed again by the VM, this is the program as the user runs it)
Outcome run(Program const& program);

// the output of the program under CPython (`python3 <temp file>`), "" when python3 is not
// there, could not be started, or the program raised. The differential step of
// tests/fuzz_test.cpp uses it for the programs of the common subset (`typed_program`); it is
// off by default (LY_FUZZ_PYTHON) because CI has no guarantee on the interpreter
String python_output(Program const& program);

// <dir>/<name>.py: the program with a `# rule / seed / depth / budget / path` header, and
// <dir>/<name>.path: the decision path on one line, what `fuzzer -r` takes back
bool save_failure(String const& dir, String const& name, Program const& program, String const& note);

// the decision path as one line of commas (`save_failure`, the `# path:` header)
String path_to_string(std::vector<int> const& path);

// the generation limits of a saved program, read back from the header of `<name>.py` (or of
// the `.path` file): `fuzzer -r` needs them to give the program back. The defaults are the
// ones of the command line (10 / 250) when the file does not say.
struct Limits {
    int max_depth = 10;
    int budget    = 250;
};
Limits read_limits(String const& file);

// a program read back from a file: the `# rule:` / `# depth:` / `# path:` header of
// `save_failure` and the text below it. The rule, the seed and the limits stay empty when the
// file does not carry them (a checked-in case is not generated), and `code` holds the whole
// text, comments included, so the program read back is the program written
Program read_program(String const& file);

}  // namespace fuzz
}  // namespace lython
