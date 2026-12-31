#pragma once

//
// The mutation engine of the fuzzer: one known break per program, and the diagnostic it must
// give
// ------------------------------------------------------------------------------------------
//
// `mutate(program, which)` applies **one** mutation, chosen by `which`, to the text of a
// program. The mutations are line based: they drop a line, rewrite the value of an annotated
// assignment, delete a bracket, re-indent a statement or move a statement out of the block it
// was in. Every one of them breaks the program in a way lython names with a stable diagnostic
// code (`E-name-undefined`, `E-type-incompatible`, `E-type-arity`, `E-syntax`,
// `E-indentation`), which is what tests/fuzz_test.cpp checks.
//
// The mutations are made on the text, so the line a mutant reports (`Mutant::line`) is a line
// of the **mutated** program: a mutation that drops a line shifts every line after it, and the
// expectation of the test is computed from the mutant, never from the program it came from.
//
// A mutation the program does not have the shape of is not applied (`applied == false`,
// `code` empty): the caller reports the skip instead of checking a diagnostic that cannot
// come. `applied` is false when the program has no line of that shape, not when lython did not
// report the error -- that is the test's job.
//
// The engine is written against the current `mutate()` API and is merged in either order with
// the ticket that fixes it (the debug prints and the garbage `bound_before` target of
// `delete_definition`): what tests/fuzz_test.cpp needs from it is `Mutation`, `Mutant`,
// `read_case`, `mutate` and `mutation_name`, and the tests read the line of a record from the
// record itself, never from `Mutant::line`.
//
#include "diagnostics.h"
#include "dtypes.h"
#include "fuzz_harness.h"

namespace lython {
namespace fuzz {

// the mutations `mutate` knows, in the order the tests walk them
enum class Mutation {
    DeleteDefinition,   // drop the line that defines a name, keep a use of it
    AnnotationType,     // the value of an annotated assignment, of the other type
    CallArity,          // drop one argument of a call to a user function
    DropBracket,        // delete one closing bracket of a call or of a display
    BadIndent,          // re-indent one statement of a block
    ReturnOutside,      // a `return` at the module level
    BreakOutside,       // a `break` outside a loop
    Count               // never used: the number of the mutations above
};

// one mutation: the mutated text and the line it touched
struct Mutant {
    // the mutated program
    String code;
    // the kind of the mutation ("delete_definition", ...)
    String kind;
    // the mutation the mutant was made with
    Mutation mutation = Mutation::DeleteDefinition;
    // the line the mutation touched, 1-based, in the mutated program, or `-1` when the mutation
    // cannot know the line of the record (`delete_definition`: the record is the use the
    // analysis reports first, and the text does not say which one that is)
    int line = -1;
    // the mutation was applied: false when the program has no line of the shape the mutation
    // needs (the caller reports the skip, it does not check a diagnostic that cannot come)
    bool applied = false;
    // the diagnostic the mutation must give, the stable code ("E-type-arity")
    String code_expected;
    // what the diagnostic must say ("" when only the code is checked: the wording of most
    // messages is not part of the contract, the two `SemaSyntaxError` messages of
    // `return_outside` / `break_outside` are)
    String fragment;
    // the name the mutation defined or used, "" when the mutation has none
    String name;
    // the line the mutation was made on in the program it came from (1-based), -1 when the
    // mutant is not applied
    int source_line = -1;
    // the line the mutation was made on ("i0: int = 1", "def f(a: int) -> int:"), trimmed
    String source_text;
};

// the name of a mutation ("delete_definition"), what the tests report and save
char const* mutation_name(Mutation mutation);

// the codes a parser reports: their record is where the parser stopped, not on the line the
// mutation touched, so its line is the record's own and is not computed from the mutation
bool parser_record(String const& code);

// the program `mutate` reads: the code and the path of a generated program, or the text of a
// checked-in case (tests/fuzz/cases). The rule, the seed and the limits are kept for
// `save_failure`
struct MutationSource {
    String           code;
    std::vector<int> path;
    std::string      rule;
    unsigned int     seed = 0;
    int              max_depth = 10;
    int              budget    = 250;
};

// a source read from a checked-in case file (tests/fuzz/cases/<name>.py)
MutationSource read_case(String const& file);

// every mutation of `program`, in the order of `Mutation`: the ones the program has the shape
// of are applied (`applied`), the others are not. The mutations are independent: each one is
// made on the program as it was generated, never on another mutant
Array<Mutant> mutate(MutationSource const& source);
Array<Mutant> mutate(Program const& program);

// the same, one mutation only
Mutant mutate(MutationSource const& source, Mutation which);
Mutant mutate(Program const& program, Mutation which);

}  // namespace fuzz
}  // namespace lython
