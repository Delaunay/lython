#pragma once

//
// Line and branch coverage of the register VM (`lython rvm --coverage`)
//
// A `Coverage` object is set on a VM (VM::coverage) before its first run: the compiler then
// records the branches of the prototypes it makes and the dispatch loop marks the instructions
// they run. The reports read the coverage once the program is over.
//
// Recording (src/rvm/vm.cpp, src/rvm/compiler.cpp)
//
//   * the compiler fills `Proto::cov` (the branch table and the bitmap of the instructions, the
//     field LY_RVM_PROTO_COVERAGE in value.h). The field is empty when the VM does not measure
//     the coverage
//   * the dispatch loop marks the instruction it fetches (one site, before the instruction runs:
//     an instruction that raises ran its line too)
//   * TEST, FORITER and SEND mark the branch they are: the VM says which side it took
//     (ProtoCoverage::mark_branch), the compiler says which side of the branch that is
//     (Compiler::close_branch)
//
// A line is covered when one of its instructions ran. A branch is `partial` when one of its two
// targets never ran. The lines a `# pragma: no cover` comment excludes are not reported (the
// pragma of a `def`, a `class` or an `if` excludes its whole block).
//
// A branch is told apart by `(line, ordinal)`: the ordinal of the branch among the branches of
// its line in its prototype, in pc order. The same code compiled twice (two VMs of the same file,
// the `lython tests` runner) gives the same ordinals, so the two recordings merge; the pc is not
// a key, it is only kept to read the bitmap of the prototype that recorded it.
//
// The record of a file is written by one VM at a time. The threads (threads.cpp) share the
// `Coverage` of the parent: a thread snapshots the prototypes of its own VM into the record of
// the file it ran while the parent may be snapshotting another file, so `Coverage` locks
// `mutex` around `for_file` and `FileCoverage::snapshot`. The bitmap of a prototype
// (`ProtoCoverage`) is written by the dispatch loop of the VM that owns it only: every VM has its
// own prototypes, so the bits themselves need no lock.
//
// The recordings are **snapshots**: a `FileCoverage` holds the lines that ran and the sides of
// each branch, never a `Proto*`. The prototypes belong to the VM that made them, which may be
// gone when the report is printed (a thread VM is destroyed once joined), and they are not GC
// roots. `VM::snapshot_coverage` takes the snapshot of the prototypes the VM holds.
//
// Hits are **not** counted: the bitmap of a line says whether one of its instructions ran. The
// ticket asks for covered and missed lines only; counting would need a counter per instruction
// instead of the bitmap (a word per instruction, written by the dispatch loop).
//

#include <cstdint>
#include <iosfwd>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace lython {

struct Module;

namespace rvm {

struct Proto;
struct VM;

// what the compiler records about one branch of a prototype (Compiler::add_branch)
struct ProtoBranch {
    int  pc     = -1;  // the instruction of the branch (TEST, FORITER, SEND)
    int  line   = -1;  // its source line
    int  ordinal = 0;  // the branch among the branches of its line in its prototype, in pc order
    // what kind of branch it is (SourceKind): the branches of the source of a line and the
    // compiled ones of that line are the same branch when they are of the same kind
    int kind = 0;
    // the two sides of the branch: the one the test jumps to (`jump`) and the one it falls
    // through to (`fallthrough`). The compiler knows which instruction is which (close_branch),
    // the VM only sets the bit of the side it took (mark_branch)
    bool taken_jump{false};
    bool taken_fallthrough{false};
    // a side the folding removed: the compiler emitted no instruction for it, so it is never
    // "missed" (the line of the branch is reported as folded)
    bool folded_jump{false};
    bool folded_fallthrough{false};
    // the line of the instruction the side lands on when the side leaves the block (the exit of a
    // loop, the end of an `if`): the statement after it, whose line the compiler reads when it
    // patches the jumps of the statement (Compiler::set_exit_lines). -1 when it is not known, and
    // then the report prints `never jumped to exit`
    int exit_line = -1;
    // a loop: the test runs again on every iteration
    bool loop{false};
    // the jump leaves the loop / leaves an `if` whose test is a constant: the instruction it
    // lands on is the one after the block, whose line is not known when the branch is closed
    bool exit_jump{false};
    // the line of the first instruction of each side of the branch, -1 when it is not known: the
    // compiler emits no instruction for a side the folding removed, and the target of a jump that
    // leaves a block is the statement after it, whose line is not known when the branch is closed.
    // The report prints them: `line 12: never jumped to 15`
    int target_jump = -1;
    int target_fallthrough = -1;
    // the source line of the instruction each side starts with, -1 when it is not known (the side
    // was folded away, or the prototype holds no instruction at that pc). This is what the report
    // prints: the target of a jump is the line of the test, which is the line of the branch itself,
    // so the line of the instruction the side starts with is the one worth printing
    int jump_line = -1;
    int fallthrough_line = -1;
};

// the recording of one prototype (Proto::cov, rvm/value.h): one bit per instruction of
// Proto::code (the instruction ran), two bits per branch (the side that ran) and the
// pc -> branch table. value.h declares the field (LY_RVM_PROTO_COVERAGE), this header defines it
struct ProtoCoverage {
    std::vector<uint64_t> executed;
    std::vector<uint64_t> taken;
    std::vector<int32_t>  branch_of;  // pc -> index in `branches`, -1 when it is not a branch
    std::vector<ProtoBranch> branches;

    void mark(int pc);
    void mark_branch(int pc, bool jumped = true);
};

// the sides of one branch of one file: the two bits of its recording, OR of the recordings of
// every prototype of the file that ran it
struct BranchSides {
    bool jump{false};
    bool fallthrough{false};
};

// what kind of branch it is (SourceBranch::kind, ProtoBranch::kind)
enum SourceKind
{
    IfKind,   // the test of an `if`, of an `elif` or of a `while`
    ForKind,  // the iteration of a `for`
    AndKind,  // an operand of an `and` / `or` chain
    TestKind, // the test of a conditional expression
    CaseKind, // a case of a `match`
};

// the branches of the source of a file, read before the constant folding: the ones the compiled
// code has none of were removed by the folding (they are reported as folded, never as missed)
struct SourceBranch {
    int  line = -1;
    int  kind = 0;  // a SourceKind
    // the lines of the block the branch guards (its body, its else clause): a branch whose block
    // is gone from the compiled code -- every line of the block is a line no prototype of the
    // file has -- is folded away: the compiler emitted neither of its sides
    std::vector<int> block;
};

struct LineRange {
    int begin = 0;
    int end   = 0;
};

// what one file recorded: the snapshot of the prototypes that ran it. Written by one VM at a
// time; the threads of a run share the `Coverage` its record belongs to (Coverage::mutex)
struct FileCoverage {
    std::string file;

    // the lines the instructions of the prototypes of the file are on (sorted, no duplicate)
    std::vector<int> lines;
    // the lines one of the instructions of the file ran on
    std::vector<int> lines_ran;
    // the branches of the file, sorted by line then ordinal
    std::vector<ProtoBranch> branches;
    // the sides that ran of each branch: the OR of the recordings of the prototypes that ran it.
    // `branches[i]` and `sides[i]` are the same branch
    std::vector<BranchSides> sides;
    // the lines the `# pragma: no cover` comments exclude (sorted, non overlapping)
    std::vector<LineRange>           excluded;
    // the branches of the source before the folding (sorted by line then kind)
    std::vector<SourceBranch>        source_branches;
    // the branches of the source of the file, read before the folding (record_coverage_source,
    // VM::compile_code) and kept here: the ones the compiled code has none of are folded away
    // (FileCoverage::snapshot)
    bool source_scanned = false;

    // the snapshot of the prototypes `protos` of the file (the ones the VM holds, and the ones of
    // the run `made`): the lines, the lines that ran and the sides of the branches, merged into
    // this record by (line, ordinal). The prototypes are read here and never kept
    void snapshot(std::vector<Proto*> const& protos);

    // the line is excluded by a pragma
    bool is_excluded(int line) const;
    // the lines of the file (executable, pragma excluded), sorted
    std::vector<int> all_lines() const;
    // the line ran: one of the instructions of the prototypes of the file on it
    bool line_ran(int line) const;
    // the branches of the file with the folded-away source branches added
    std::vector<ProtoBranch> all_branches() const;
    // the sides that ran of the branch `index` of `all_branches`
    BranchSides sides_of(int index) const;
    // the sides of the branches that never ran, in the order of the source, each naming the line
    // of the target that never ran ("line 12: never jumped to 15"; `never jumped to exit` when
    // the side leaves the block and the line of its target is not known). A side the folding
    // removed is not listed: the compiler emitted neither side of it
    std::vector<std::string> missing_branches() const;

    // the summary numbers of the file
    std::size_t statements() const;
    std::size_t missed() const;
    std::size_t branch_count() const;
    std::size_t partial_count() const;
    int percent() const;
};

// one coverage of a run: the files in the order they were first seen
struct Coverage {
    std::vector<FileCoverage> files;
    // the record of a file is written by one VM at a time: the threads (threads.cpp) share this
    // object and snapshot their own prototypes into it while the parent runs. Held around
    // `for_file` and `FileCoverage::snapshot`
    std::mutex mutex;

    // the record of `file`, made when it is not there yet
    FileCoverage& for_file(std::string const& file);
    // the record of `file`, null when the file was not recorded
    FileCoverage const* find_file(std::string const& file) const;

    // the files the reports show: the ones the `--cov-include` / `--cov-omit` globs keep, minus
    // the standard library and the pseudo files (`<string>`, `<stdin>`, `<thread>`, ...)
    std::vector<FileCoverage*> reported(std::vector<std::string> const& include = {},
                                        std::vector<std::string> const& omit = {}) const;

    // the source of `file` through the loaders of `vm` (VM::read_source), so the frozen modules
    // are read too; empty when it cannot be read
    std::string read_source(VM& vm, std::string const& file) const;
};

// the text summary of the ticket and the branches that never ran:
//
//   Name                       Stmts   Miss Branch Partial   Cover
//   tests/coverage/x.py          24      3      10        2      87%
//   TOTAL                        24      3      10        2      87%
//
// `missing` is the list of the branches that never ran, each naming the line of the target that
// never ran ("line 12: never jumped to 15"); a branch the folding removed is not listed: the
// compiler emitted neither side of it
void coverage_text(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {},
                   bool missing = true);

// the reports of the other formats, all of them reading the same records as coverage_text:
//
//   * `lcov`: an LCOV tracefile, one record per file (`SF:`, `DA:`, `BRDA:`, `LF`, `LH`, `BRF`,
//     `BRH`, `end_of_record`). A `DA` line holds 1: the bitmap of a line says whether one of its
//     instructions ran, the hits are not counted (coverage.h, the header note). A `BRDA` holds
//     the number of times the side ran, which is 1 or 0 for the same reason; a branch the
//     folding removed is `-` (no data: lcov reads it as "not covered", it is not one of ours)
//   * `json`: one object per file (`file`, `statements`, `missed`, `branches`, `partial`,
//     `percent`, `lines[]`, `branches[]`), the whole document dumped with json::dump
//   * `annotate`: the source of each file with the coverage.py prefixes: `>>>>>> ` a line that
//     ran, `!!!!! ` a line that did not, `????? ` an excluded one. The source is read through
//     VM::read_source, so a frozen module is annotated too
//
// `format` is the name of the report (`text`, `lcov`, `json`, `annotate`); an unknown name writes
// the text report.
void coverage_report(std::string const& format, Coverage const& coverage, VM& vm, std::ostream& out,
                     std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {});

// ---------------------------------------------------------------------------
// the compile time side (called by compiler.cpp and vm.cpp)
// ---------------------------------------------------------------------------

// what the coverage reads of the source of a file before the constant folding: its branches and
// the ranges its `# pragma: no cover` comments exclude
struct CoverageSource {
    std::vector<SourceBranch> branches;
    std::vector<LineRange>    excluded;
};

// the branches of the source `mod` and the ranges of its `# pragma: no cover` comments, read
// before the folding (analyse_code): the folding may rewrite the tree, the ranges are line ranges
void scan_coverage_source(VM& vm, std::string const& file, lython::Module* mod, CoverageSource& out);

// the branches of the source of `file` read before the folding, merged into its record once the
// code is compiled (compile_code): a branch the compiled code has none of was folded away
void record_coverage_source(VM& vm, std::string const& file, CoverageSource const& source);

}  // namespace rvm
}  // namespace lython