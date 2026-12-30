#pragma once

//
// Line and branch coverage of the register VM (`lython rvm --coverage`, `lython tests --coverage`)
//
// A `Coverage` object is shared by a VM (VM::coverage) and by the threads it starts (threads.cpp
// ThreadJob::coverage): every VM of a run records into the same one, which the reports read once
// the program is over.
//
// Recording (src/rvm/vm.cpp, src/rvm/compiler.cpp)
//
//   * the compiler fills `Proto::cov` (the branch table and the bitmap of the instructions) of
//     the prototypes it makes while `VM::coverage` is set; the prototypes keep it after the run
//     (`VM::protos`), the reports read it there
//   * the dispatch loop marks the instruction it fetches (one site, before the instruction runs:
//     an instruction that raises ran its line too)
//   * TEST, FORITER and SEND mark the branch they are: the VM says which side it took
//     (mark_branch), the compiler says which side of the branch that is (close_branch)
//
// A line is covered when one of its instructions ran. A branch is `partial` when one of its two
// targets never ran. The lines a `# pragma: no cover` excludes are not reported (the pragma of a
// `def`, a `class` or an `if` excludes its whole block).
//
// Reports (coverage.cpp)
//
//   text       the summary of the ticket (Stmts / Miss / Branch / Partial / Cover) and the
//              branches that never ran
//   lcov       an LCOV tracefile (SF / DA / BRDA / LF / LH / BRF / BRH / end_of_record)
//   json       one object per file (src/json/json.h, as diagnostics_json.cpp)
//   annotate   the source with the prefixes of coverage.py (`>>>>>> `, `!!!!! `, `????? `)
//
// Hits are **not** counted: the bitmap of a line says whether one of its instructions ran, so
// every record is `DA:<line>,1`. Counting would need a counter per instruction instead of the
// bitmap (a word per instruction, written by the dispatch loop); the ticket asks for covered and
// missed lines only.
//

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace lython {

struct Module;

namespace rvm {

// the coverage of a prototype (Proto::cov): the branch table and the bitmap of its instructions,
// made by the compiler only while VM::coverage is set. The type is defined here and used in
// value.h (LY_RVM_PROTO_COVERAGE): a translation unit that includes value.h without this header
// sees a field of an incomplete type it never reads
struct ProtoCoverage;

struct Proto;
struct VM;

// what the compiler records about one branch of a prototype (see Compiler::add_branch)
struct ProtoBranch {
    int  pc     = -1;  // the instruction of the branch (TEST, FORITER, SEND)
    int  line   = -1;  // its source line
    // the two sides of the branch: the one the test jumps to (`jump`) and the one it falls through
    // to (`fallthrough`). The compiler knows which instruction is which (close_branch); the VM
    // only sets the bit of the side it took (mark_branch), so a side that never ran is the one
    // the branch never jumped to
    bool taken_jump{false};
    bool taken_fallthrough{false};
    // the side the folding removed: the block is a constant, the compiler emits neither side
    bool folded_jump{false};
    bool folded_fallthrough{false};
    // a loop: the test runs again on every iteration
    bool loop{false};
};

// the recording of one prototype (Proto::cov, rvm/value.h): one bit per instruction of
// Proto::code (the instruction ran), one bit per branch (the side that ran) and the pc -> branch
// table. value.h declares the field (LY_RVM_PROTO_COVERAGE), this header defines it: a prototype
// does not need it, only the VM does, and only while it measures the coverage
struct ProtoCoverage {
    std::vector<uint64_t> executed;
    std::vector<uint64_t> taken;
    std::vector<int32_t>  branch_of;  // pc -> index in `branches`, -1 when it is not a branch
    std::vector<ProtoBranch> branches;

    void mark(int pc);
    void mark_branch(int pc, bool jumped = true);
    // OR the bits of another recording of the same prototype (the same code: the same pcs)
    void merge(ProtoCoverage const& other);
};

// the branches of the source of a file, read before the constant folding: the ones the compiled
// code has none of were removed by the folding (they are reported as folded, never as missed)
struct SourceBranch {
    int  line = -1;
    int  kind = 0;  // 0 an if / while, 1 a for, 2 a boolop, 3 an ifexp, 4 a match
    // the folded away sides of the branch, filled by FileCoverage::all_branches
    bool folded_jump{false};
    bool folded_fallthrough{false};
};

struct LineRange {
    int begin = 0;
    int end   = 0;
};

// what one VM recorded of one file
struct FileCoverage {
    std::string file;

    // the lines the instructions of the prototypes of the file are on (sorted, no duplicate)
    std::vector<int> lines;
    // the branches the prototypes of the file have, sorted by line then pc
    std::vector<ProtoBranch> branches;
    // the lines the `# pragma: no cover` comments exclude (sorted, non overlapping)
    std::vector<LineRange> excluded;
    // the branches of the source before the folding (sorted by line then kind)
    std::vector<SourceBranch> source_branches;

    // the recording of each prototype of the file that ran (VM::protos), in the order of the
    // prototypes; the reports read them through the VM
    std::vector<Proto*> protos;

    // OR the lines, the branches and the recordings of `other` (by source line: the threads
    // recompile the main module, their pcs are not the ones of this VM)
    void merge(FileCoverage const& other);

    // the line is excluded by a pragma
    bool is_excluded(int line) const;

    // the branches of the file with their recording merged, sorted by line then pc: the compiled
    // ones, then the ones of the source the folding removed (a source branch whose line has no
    // instruction at all, FileCoverage::all_branches)
    std::vector<ProtoBranch> all_branches() const;
    // the lines of the file (executable, pragma excluded), sorted
    std::vector<int> all_lines() const;
    // the line ran: one of the instructions of the prototypes of the file on it
    bool line_ran(int line) const;
    // the branches that never ran ("line 12: never jumped to 15"), the folded ones last
    std::vector<std::string> missing_branches() const;

    // the summary numbers of the file: the statements and the missed ones, the branches and the
    // partial ones, and the coverage percent
    std::size_t statements() const;
    std::size_t missed() const;
    std::size_t branch_count() const;
    std::size_t partial_count() const;
    int percent() const;
};

// one coverage of a run: the files in the order they were first seen. The threads of a VM record
// into the same object from their own thread (threads.cpp, ThreadJob::coverage): `mutex` guards it
struct Coverage {
    std::vector<std::shared_ptr<FileCoverage>> files;
    // guards `files` and the records: the threads of a VM record into the same coverage from
    // their own thread (threads.cpp, ThreadJob::coverage). mutable: the reports are read-only
    mutable std::mutex mutex;

    // the file record of `file`, made when it is not there yet
    FileCoverage& for_file(std::string const& file);
    // the record of `file`, null when the file was not recorded
    FileCoverage* find_file(std::string const& file) const;

    // OR everything `other` recorded into this coverage (by source line)
    void merge(Coverage const& other);

    // the files the reports show: the ones not excluded by the `--cov-include` / `--cov-omit`
    // globs, minus the standard library and the pseudo files (`<string>`, `<stdin>`, ...)
    std::vector<FileCoverage*> reported(std::vector<std::string> const& include,
                                        std::vector<std::string> const& omit) const;

    // the source of `file` through the loaders of `vm` (VM::read_source), so the frozen modules
    // are annotated too; empty when it cannot be read
    std::string read_source(VM& vm, std::string const& file) const;
};

// ---------------------------------------------------------------------------
// the reports (coverage.cpp)
// ---------------------------------------------------------------------------

enum class CoverageReport
{
    Text,
    Lcov,
    Json,
    Annotate,
};

// the name of a report (`text`, `lcov`, `json`, `annotate`); an unknown name is the text report
CoverageReport coverage_report_kind(std::string const& name);

// the text summary of the ticket and the branches that never ran:
//
//   Name                 Stmts   Miss  Branch  Partial  Cover
//   tests/coverage/x.py     24      3      10        2    87%
//   TOTAL                   24      3      10        2    87%
//
// `missing` is the list of the branches that never ran ("line 12: never jumped to 15"), the
// folded ones are listed too ("line 12: folded away")
void coverage_text(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {},
                   bool missing = true);

// an LCOV tracefile, one record per file
void coverage_lcov(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {});

// a JSON document: one object per file (file, statements, missed, branches, partial, percent,
// lines[], branches[])
void coverage_json(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {});

// the source of each file with the prefixes of coverage.py
void coverage_annotate(Coverage const& coverage, VM& vm, std::ostream& out,
                       std::vector<std::string> const& include = {}, std::vector<std::string> const& omit = {});

// ---------------------------------------------------------------------------
// the compile time side (called by compiler.cpp and vm.cpp)
// ---------------------------------------------------------------------------

// the lines and the branches of the prototypes `protos` of `file` (the prototypes of the file
// the VM holds), merged into its record. Called at the end of a compilation
void collect_coverage(VM& vm, std::string const& file, std::vector<Proto*> const& protos);

// what the coverage reads of the source of a file before the constant folding: its branches and
// the ranges its `# pragma: no cover` comments exclude (CoverageSource)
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

// the prototypes of the file `file` the VM holds (VM::protos) and the ones `made` (the prototypes
// of a run that is over) add to its record. Called before a report of a run several VMs shared:
// the prototypes of a file are made by its VM (the threads recompile the main module in their own)
void collect_file_coverage(VM& vm, std::string const& file, std::vector<Proto*> const& made);

}  // namespace rvm
}  // namespace lython