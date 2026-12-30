#include "rvm/coverage.h"

#include "ast/nodes.h"
#include "json/json.h"
#include "rvm/library.h"
#include "rvm/value.h"
#include "rvm/vm.h"

#include <algorithm>
#include <functional>
#include <iomanip>
#include <map>
#include <ostream>
#include <regex>
#include <set>
#include <sstream>
#include <tuple>

namespace lython {
namespace rvm {

namespace {

// the pseudo files are never reported: `<string>` (the code given to exec / eval), `<stdin>`,
// `<frozen ...>`, `<thread>` (the bootstrap of a thread)
bool is_pseudo_file(std::string const& file) {
    return file.size() >= 2 && file.front() == '<' && file.back() == '>';
}

// a `*` glob: the pattern is matched against the whole name, `?` against one character
bool glob_match(std::string const& pattern, std::string const& name) {
    std::size_t p = 0, n = 0;
    std::size_t star = std::string::npos, mark = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '?') {
            p += 1;
            n += 1;
            continue;
        }
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = n;
            continue;
        }
        if (p < pattern.size() && pattern[p] == name[n]) {
            p += 1;
            n += 1;
            continue;
        }
        if (star != std::string::npos) {
            p = star + 1;
            mark += 1;
            n = mark;
            continue;
        }
        return false;
    }
    while (p < pattern.size() && pattern[p] == '*') {
        p += 1;
    }
    return p == pattern.size();
}

bool any_glob(std::vector<std::string> const& globs, std::string const& name) {
    for (std::string const& glob: globs) {
        if (glob_match(glob, name)) {
            return true;
        }
        // a pattern with no `*` is a path or a directory: `tests/coverage/x.py` and
        // `tests/coverage` match the file and everything under it, like the --cov-include /
        // --cov-omit globs of the other coverage tools read
        if (glob.find('*') == std::string::npos && glob.find('?') == std::string::npos) {
            if (name == glob) {
                return true;
            }
            std::string prefix = glob;
            if (prefix.empty() || prefix.back() != '/') {
                prefix += '/';
            }
            if (name.rfind(prefix, 0) == 0) {
                return true;
            }
        }
        // the record holds the path the program ran under, which is not always the one the
        // command line names (`lython rvm --file /tmp/x.py` records `/tmp/x.py`, a ctest runs
        // from the build directory): a pattern with no `*` that matched nothing is matched
        // against the file again with its directory taken out, so `--cov-omit tests/coverage`
        // and `--cov-include if_else.py` work whatever the path of the record is. A pattern with
        // a `*` is matched against the whole name only: `tests/coverage/*` is the directory of
        // the record, not its last component
        if (glob.find('*') == std::string::npos && glob.find('?') == std::string::npos) {
            std::size_t slash = name.find_last_of('/');
            if (slash != std::string::npos && glob_match(glob, name.substr(slash + 1))) {
                return true;
            }
        }
    }
    return false;
}

// the file is omitted by default: the standard library (library.h) and the pseudo files
bool default_omitted(std::string const& file) {
    if (is_pseudo_file(file)) {
        return true;
    }
    std::string const& library = default_library_dir();
    if (!library.empty() && file.rfind(library, 0) == 0) {
        return true;
    }
    return false;
}

bool branch_before(ProtoBranch const& a, ProtoBranch const& b) {
    if (a.line != b.line) {
        return a.line < b.line;
    }
    return a.ordinal < b.ordinal;
}

bool source_before(SourceBranch const& a, SourceBranch const& b) {
    if (a.line != b.line) {
        return a.line < b.line;
    }
    return a.kind < b.kind;
}

// the bit of the instruction `pc` of `proto`
bool instruction_ran(Proto* proto, int pc) {
    if (proto == nullptr || pc < 0 || pc >= int(proto->cov.executed.size()) * 64) {
        return false;
    }
    return (proto->cov.executed[std::size_t(pc) / 64] >> (pc % 64)) & 1;
}

// the bit of the branch `index` of `proto`: the side that ran
bool branch_ran(Proto* proto, int index, bool jump_side) {
    if (proto == nullptr || index < 0 || index * 2 >= int(proto->cov.taken.size()) * 64) {
        return false;
    }
    std::size_t bit = std::size_t(index) * 2 + (jump_side ? 0 : 1);
    return (proto->cov.taken[bit / 64] >> (bit % 64)) & 1;
}

}  // namespace

// ---------------------------------------------------------------------------
// ProtoCoverage
// ---------------------------------------------------------------------------

void ProtoCoverage::mark(int pc) {
    if (pc < 0 || pc >= int(executed.size()) * 64) {
        return;
    }
    executed[std::size_t(pc) / 64] |= uint64_t(1) << (pc % 64);
}

void ProtoCoverage::mark_branch(int pc, bool jumped) {
    if (pc < 0 || pc >= int(branch_of.size())) {
        return;
    }
    int index = branch_of[std::size_t(pc)];
    if (index < 0 || index * 2 + 1 >= int(taken.size()) * 64) {
        return;
    }
    // two bits per branch: the side that ran, the jump side in the even bit and the fallthrough
    // one in the odd one. `jumped` says which side the VM took; which of the two is the jump side
    // is the compiler's (ProtoBranch::taken_jump)
    std::size_t bit = std::size_t(index) * 2 + (jumped ? 0 : 1);
    taken[bit / 64] |= uint64_t(1) << (bit % 64);
}

// ---------------------------------------------------------------------------
// FileCoverage
// ---------------------------------------------------------------------------

bool FileCoverage::is_excluded(int line) const {
    for (LineRange const& range: excluded) {
        if (line >= range.begin && line <= range.end) {
            return true;
        }
    }
    return false;
}

// the branches of the prototypes `protos`, each with the ordinal that tells it apart: the
// ordinal of the branch among the branches of its line in its prototype, in pc order. The same
// code compiled twice gives the same ordinals, so the recordings of two VMs of the same file
// merge; the pc is only kept to read the bitmap of the prototype that recorded it
struct RecordedBranch {
    ProtoBranch branch;
    BranchSides sides;
};

static std::vector<RecordedBranch> record_branches(std::vector<Proto*> const& protos,
                                                   std::vector<SourceBranch> const& source_branches) {
    std::vector<RecordedBranch> out;
    // the lines the prototypes of the file are on, the ordinals of the branches of each line of
    // each prototype (the same code compiled twice gives the same ordinals), and the ordinals of
    // the folded branches of each line
    std::set<int> compiled;
    // the kinds of the branches the compiled code has on each line: a source branch of a kind the
    // line already has is that compiled branch (see below)
    std::map<int, std::set<int>> compiled_kinds;
    std::map<int, int>           folded_per_line;
    for (Proto* proto: protos) {
        if (proto == nullptr) {
            continue;
        }
        std::map<int, int> per_line;
        for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
            int line = proto->lines[pc];
            if (line <= 0) {
                continue;
            }
            compiled.insert(line);
            if (pc >= proto->cov.branch_of.size()) {
                continue;
            }
            int index = proto->cov.branch_of[pc];
            if (index < 0) {
                continue;
            }
            compiled_kinds[line].insert(proto->cov.branches[std::size_t(index)].kind);
            RecordedBranch recorded;
            recorded.branch.pc      = int(pc);
            recorded.branch.line    = line;
            recorded.branch.ordinal = per_line[line]++;
            ProtoBranch const& made = proto->cov.branches[std::size_t(index)];
            recorded.branch.kind    = made.kind;
            recorded.branch.loop    = made.loop;
            recorded.branch.exit_jump = made.exit_jump;
            // the target lines the compiler read: the report prints them, and the recording of
            // another prototype of the same branch has the same ones
            recorded.branch.target_jump        = made.target_jump;
            recorded.branch.target_fallthrough = made.target_fallthrough;
            recorded.sides.jump     = branch_ran(proto, index, true);
            recorded.sides.fallthrough = branch_ran(proto, index, false);
            out.push_back(std::move(recorded));
        }
    }

    // the branches of the source of the file the folding removed: a source branch on a line the
    // compiled code has no *branch* on is a branch the folding removed: the statement is gone
    // before it compiles, so the compiler never emitted its TEST (the scan of analyse_code, which
    // ran before the folding, does -- coverage.h, VM::coverage_sources).
    //
    // A source branch on a line the compiled code still has a branch on is that compiled branch,
    // except when the operand is on a line of its own: `flag and flag > 0` compiles one TEST on
    // the line of the `if` for the first operand and one on the line of the second operand, so
    // the second operand of a longer chain (`a and b and c`, all on one line) is a branch the
    // compiled code has none of. A source branch of a line that has a compiled branch is dropped
    // only when its kind is the one the compiled branch is: an `if` and the TEST of its test are
    // the same branch, an operand of an `and` is not
    for (SourceBranch const& source: source_branches) {
        if (source.line <= 0) {
            continue;
        }
        auto kinds = compiled_kinds.find(source.line);
        if (kinds != compiled_kinds.end() && kinds->second.count(source.kind) != 0) {
            continue;
        }
        RecordedBranch recorded;
        recorded.branch.pc                 = -1;
        recorded.branch.line               = source.line;
        recorded.branch.ordinal            = folded_per_line[source.line]++;
        recorded.branch.folded_jump        = true;
        recorded.branch.folded_fallthrough = true;
        out.push_back(std::move(recorded));
    }

    std::stable_sort(out.begin(), out.end(),
                     [](RecordedBranch const& a, RecordedBranch const& b) {
                         return branch_before(a.branch, b.branch);
                     });
    return out;
}

void FileCoverage::snapshot(std::vector<Proto*> const& protos) {
    // the branches of the source of the file the folding removed are read here, once: the scan of
    // analyse_code ran before the folding (VM::coverage_sources), the compiled code is over
    if (!source_scanned) {
        auto found = source_of.find(file);
        if (found != source_of.end()) {
            source_branches = found->second;
            source_scanned  = true;
        }
    }
    // the lines the prototypes of the file are on, and the ones that ran
    std::set<int> seen(begin(lines), end(lines));
    std::set<int> ran(begin(lines_ran), end(lines_ran));
    for (Proto* proto: protos) {
        if (proto == nullptr) {
            continue;
        }
        for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
            int line = proto->lines[pc];
            if (line <= 0) {
                continue;
            }
            seen.insert(line);
            if (instruction_ran(proto, int(pc))) {
                ran.insert(line);
            }
        }
    }
    lines.assign(seen.begin(), seen.end());
    lines_ran.assign(ran.begin(), ran.end());

    // the branches by (line, ordinal): a side that ran in one recording of the branch stays taken
    //
    // the keys are the ones of the branches this record already holds: a second VM of the same
    // file snapshots into the same record, and its branches are the ones of the first one (the
    // same code, so the same ordinals). Without them every snapshot would append its own branches
    // and the report would list each branch once per VM
    std::map<std::tuple<int, int, int>, std::size_t> index_of;
    for (std::size_t i = 0; i < branches.size(); i++) {
        // the kind is part of the key: the folded branches of a line are appended after the
        // compiled ones of that line, so two branches of one line may share an ordinal
        index_of[std::make_tuple(branches[i].line, branches[i].kind, branches[i].ordinal)] = i;
    }
    for (RecordedBranch const& recorded: record_branches(protos, source_branches)) {
        auto key = std::make_tuple(recorded.branch.line, recorded.branch.kind, recorded.branch.ordinal);
        auto at  = index_of.find(key);
        if (at != index_of.end()) {
            std::size_t      at_index = at->second;
            ProtoBranch&     kept     = branches[at_index];
            kept.taken_jump         = kept.taken_jump || recorded.branch.taken_jump;
            kept.taken_fallthrough  = kept.taken_fallthrough || recorded.branch.taken_fallthrough;
            kept.loop               = kept.loop || recorded.branch.loop;
            kept.exit_jump          = kept.exit_jump || recorded.branch.exit_jump;
            if (kept.target_jump < 0) {
                kept.target_jump = recorded.branch.target_jump;
            }
            if (kept.target_fallthrough < 0) {
                kept.target_fallthrough = recorded.branch.target_fallthrough;
            }
            sides[at_index].jump    = sides[at_index].jump || recorded.sides.jump;
            sides[at_index].fallthrough = sides[at_index].fallthrough || recorded.sides.fallthrough;
            continue;
        }
        index_of[key] = branches.size();
        branches.push_back(recorded.branch);
        sides.push_back(recorded.sides);
    }
    std::stable_sort(branches.begin(), branches.end(), branch_before);
    // the sort above moved the branches: the sides follow them
    std::vector<BranchSides> sorted;
    sorted.reserve(sides.size());
    for (std::size_t i = 0; i < branches.size(); i++) {
        auto at = index_of.find(std::make_tuple(branches[i].line, branches[i].kind, branches[i].ordinal));
        sorted.push_back(at == index_of.end() ? BranchSides() : sides[at->second]);
    }
    sides = std::move(sorted);
}

std::vector<ProtoBranch> FileCoverage::all_branches() const { return branches; }

BranchSides FileCoverage::sides_of(int index) const {
    if (index < 0 || index >= int(sides.size())) {
        return BranchSides();
    }
    return sides[std::size_t(index)];
}

std::vector<int> FileCoverage::all_lines() const {
    std::vector<int> out;
    for (int line: lines) {
        if (!is_excluded(line)) {
            out.push_back(line);
        }
    }
    return out;
}

bool FileCoverage::line_ran(int line) const {
    return std::binary_search(begin(lines_ran), end(lines_ran), line);
}

// the two sides of a branch that never ran, in the order of the source. A side the folding
// removed is not "missed": the compiler emitted neither side of it
static std::vector<bool> missing_sides(ProtoBranch const& branch, BranchSides const& sides) {
    std::vector<bool> out;
    if (branch.folded_jump && branch.folded_fallthrough) {
        return out;
    }
    if (!sides.jump) {
        out.push_back(true);
    }
    if (!sides.fallthrough) {
        out.push_back(false);
    }
    return out;
}

// the target of a side of a branch that never ran, as the report prints it: the line of the first
// instruction of that side (the compiler read it in close_branch). A side whose target line is not
// known -- the compiler emitted no instruction for it, or the jump leaves the block and lands on
// the statement after it -- prints nothing (`line 12: never jumped to`)
static std::string target_text(ProtoBranch const& branch, bool jump_side) {
    int line = jump_side ? branch.target_jump : branch.target_fallthrough;
    return line > 0 ? std::to_string(line) : std::string();
}

std::vector<std::string> FileCoverage::missing_branches() const {
    std::vector<std::string> out;
    std::vector<ProtoBranch> all = all_branches();
    for (std::size_t i = 0; i < all.size(); i++) {
        for (bool side: missing_sides(all[i], sides_of(int(i)))) {
            out.push_back("line " + std::to_string(all[i].line) + ": never jumped " +
                          (side ? "to " : "past ") + target_text(all[i], side));
        }
    }
    return out;
}

std::size_t FileCoverage::statements() const { return all_lines().size(); }

std::size_t FileCoverage::missed() const {
    std::size_t out = 0;
    for (int line: all_lines()) {
        if (!line_ran(line)) {
            out += 1;
        }
    }
    return out;
}

std::size_t FileCoverage::branch_count() const { return all_branches().size(); }

std::size_t FileCoverage::partial_count() const {
    std::vector<ProtoBranch> all = all_branches();
    std::size_t              out = 0;
    for (std::size_t i = 0; i < all.size(); i++) {
        if (!missing_sides(all[i], sides_of(int(i))).empty()) {
            out += 1;
        }
    }
    return out;
}

int FileCoverage::percent() const {
    std::size_t total = statements();
    if (total == 0) {
        return 100;
    }
    return int((total - missed()) * 100 / total);
}

FileCoverage& Coverage::for_file(std::string const& file) {
    if (FileCoverage const* found = find_file(file)) {
        return const_cast<FileCoverage&>(*found);
    }
    files.emplace_back();
    files.back().file = file;
    return files.back();
}

FileCoverage const* Coverage::find_file(std::string const& file) const {
    for (FileCoverage const& coverage: files) {
        if (coverage.file == file) {
            return &coverage;
        }
    }
    return nullptr;
}

std::vector<FileCoverage*> Coverage::reported(std::vector<std::string> const& include,
                                              std::vector<std::string> const& omit) const {
    std::vector<FileCoverage*> out;
    for (FileCoverage const& coverage: files) {
        if (!include.empty() && !any_glob(include, coverage.file)) {
            continue;
        }
        if (any_glob(omit, coverage.file) || default_omitted(coverage.file)) {
            continue;
        }
        out.push_back(const_cast<FileCoverage*>(&coverage));
    }
    return out;
}

std::string Coverage::read_source(VM& vm, std::string const& file) const {
    // the source the VM compiled (VM::sources, analyse_code): the program that ran under this
    // path, whatever the loaders of the VM can read now (a ctest runs from the build directory,
    // the relative path of the record is not one the loaders resolve)
    auto found = vm.sources.find(file);
    if (found != vm.sources.end() && !found->second.empty()) {
        return found->second;
    }
    // else the loaders (VM::read_source): the disk with FileRead, the frozen modules, the memory
    // file systems of a sandbox
    std::string text;
    if (vm.read_source(file, text)) {
        return text;
    }
    return std::string();
}

// ---------------------------------------------------------------------------
// the reports
// ---------------------------------------------------------------------------

namespace {

// the summary numbers of a set of files
struct Totals {
    std::size_t statements = 0;
    std::size_t missed     = 0;
    std::size_t branches   = 0;
    std::size_t partial    = 0;

    void add(FileCoverage const& file) {
        statements += file.statements();
        missed     += file.missed();
        branches   += file.branch_count();
        partial    += file.partial_count();
    }

    int percent() const {
        return statements == 0 ? 100 : int((statements - missed) * 100 / statements);
    }
};

}  // namespace

void coverage_text(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include, std::vector<std::string> const& omit,
                   bool missing) {
    (void)vm;
    std::vector<FileCoverage*> files = coverage.reported(include, omit);
    if (files.empty()) {
        return;
    }

    std::vector<std::pair<std::string, std::vector<std::string>>> gaps;
    Totals totals;
    std::size_t width = std::string("Name").size();
    for (FileCoverage* file: files) {
        width = std::max(width, file->file.size());
    }

    std::ostringstream body;
    for (FileCoverage* file: files) {
        std::vector<ProtoBranch> branches = file->all_branches();
        totals.add(*file);
        body << std::left << std::setw(int(width)) << file->file << std::right << std::setw(7)
             << file->statements() << std::setw(7) << file->missed() << std::setw(7)
             << branches.size() << std::setw(8) << file->partial_count() << std::setw(8)
             << std::to_string(file->percent()) << "%\n";

        if (!missing) {
            continue;
        }
        std::vector<std::string> lines;
        for (std::size_t i = 0; i < branches.size(); i++) {
            for (std::size_t side = 0; side < 2; side++) {
                bool const jumped = side == 0;
                if (jumped ? file->sides_of(int(i)).jump : file->sides_of(int(i)).fallthrough) {
                    continue;
                }
                lines.push_back("  line " + std::to_string(branches[i].line) + ": never jumped " +
                                (jumped ? "to " : "past ") + target_text(branches[i], jumped));
            }
        }
        if (!lines.empty()) {
            gaps.emplace_back(file->file, std::move(lines));
        }
    }

    out << std::left << std::setw(int(width)) << "Name" << std::right << std::setw(7) << "Stmts"
        << std::setw(7) << "Miss" << std::setw(7) << "Branch" << std::setw(8) << "Partial"
        << std::setw(8) << "Cover" << "\n";
    out << body.str();
    out << std::left << std::setw(int(width)) << "TOTAL" << std::right << std::setw(7) << totals.statements
        << std::setw(7) << totals.missed << std::setw(7) << totals.branches << std::setw(8) << totals.partial
        << std::setw(8) << std::to_string(totals.percent()) << "%\n";

    for (auto const& [file, lines]: gaps) {
        out << file << ":\n";
        for (std::string const& line: lines) {
            out << line << "\n";
        }
    }
}

// the LCOV tracefile (coverage.h): one record per file.
//
//   SF:<file>            the source file of the record
//   DA:<line>,<hits>     the line ran (1) or not (0); the hits are not counted (coverage.h)
//   BRDA:<line>,<block>,<branch>,<taken>
//                        one side of a branch: 1 when it ran, 0 when it did not, `-` when the
//                        folding removed it (lcov reads `-` as "no data", not as "missed")
//   LF / LH              the lines found and the ones hit
//   BRF / BRH            the branches found and the ones hit
//   end_of_record
void coverage_lcov(Coverage const& coverage, std::ostream& out, std::vector<FileCoverage*> const& files) {
    for (FileCoverage* file: files) {
        std::vector<ProtoBranch> branches = file->all_branches();
        std::vector<int>         lines    = file->all_lines();
        out << "SF:" << file->file << "\n";
        for (int line: lines) {
            out << "DA:" << line << "," << (file->line_ran(line) ? 1 : 0) << "\n";
        }
        // the branches of a line are numbered from 0, in the order of the record (line then
        // ordinal): the block of a branch is its line, lcov only needs the pair to tell the
        // sides of one branch apart
        for (std::size_t i = 0; i < branches.size(); i++) {
            BranchSides const sides = file->sides_of(int(i));
            for (std::size_t side = 0; side < 2; side++) {
                bool const jumped = side == 0;
                out << "BRDA:" << branches[i].line << "," << branches[i].line << "," << side << ",";
                if (jumped ? branches[i].folded_jump : branches[i].folded_fallthrough) {
                    out << "-";
                } else {
                    out << (jumped ? sides.jump : sides.fallthrough) ? 1 : 0;
                }
                out << "\n";
            }
        }
        std::size_t found = 0, hit = 0;
        for (int line: lines) {
            found += 1;
            hit += file->line_ran(line) ? 1 : 0;
        }
        // the branches lcov finds: the sides of every branch, the ones the folding removed not
        // counted (they are not of the file). A side that ran is hit
        std::size_t branches_found = 0, branches_hit = 0;
        for (std::size_t i = 0; i < branches.size(); i++) {
            BranchSides const sides = file->sides_of(int(i));
            for (std::size_t side = 0; side < 2; side++) {
                bool const jumped = side == 0;
                if (jumped ? branches[i].folded_jump : branches[i].folded_fallthrough) {
                    continue;
                }
                branches_found += 1;
                branches_hit += (jumped ? sides.jump : sides.fallthrough) ? 1 : 0;
            }
        }
        out << "LF:" << found << "\n"
            << "LH:" << hit << "\n"
            << "BRF:" << branches_found << "\n"
            << "BRH:" << branches_hit << "\n"
            << "end_of_record\n";
    }
}

// the JSON document of the coverage (coverage.h): one object per file, dumped with json::dump
json::Value file_json(FileCoverage const& file) {
    std::vector<ProtoBranch> branches = file.all_branches();
    json::Object             members;
    members.emplace_back("file", json::Value(file.file));
    members.emplace_back("statements", json::Value(int64_t(file.statements())));
    members.emplace_back("missed", json::Value(int64_t(file.missed())));
    members.emplace_back("branches", json::Value(int64_t(file.branch_count())));
    members.emplace_back("partial", json::Value(int64_t(file.partial_count())));
    members.emplace_back("percent", json::Value(int64_t(file.percent())));

    json::Array lines;
    for (int line: file.all_lines()) {
        json::Object line_members;
        line_members.emplace_back("lineno", json::Value(int64_t(line)));
        line_members.emplace_back("executed", json::Value(file.line_ran(line)));
        lines.push_back(json::Value(std::move(line_members)));
    }
    members.emplace_back("lines", json::Value(std::move(lines)));

    json::Array branch_json;
    for (std::size_t i = 0; i < branches.size(); i++) {
        BranchSides const sides = file.sides_of(int(i));
        json::Object      branch_members;
        branch_members.emplace_back("lineno", json::Value(int64_t(branches[i].line)));
        branch_members.emplace_back("ordinal", json::Value(int64_t(branches[i].ordinal)));
        branch_members.emplace_back("kind", json::Value(int64_t(branches[i].kind)));
        branch_members.emplace_back("loop", json::Value(branches[i].loop));
        branch_members.emplace_back("jump", json::Value(sides.jump));
        branch_members.emplace_back("fallthrough", json::Value(sides.fallthrough));
        branch_members.emplace_back("folded_jump", json::Value(branches[i].folded_jump));
        branch_members.emplace_back("folded_fallthrough", json::Value(branches[i].folded_fallthrough));
        branch_json.push_back(json::Value(std::move(branch_members)));
    }
    members.emplace_back("branches", json::Value(std::move(branch_json)));
    return json::Value(std::move(members));
}

void coverage_json(Coverage const& coverage, std::ostream& out, std::vector<FileCoverage*> const& files) {
    json::Array  files_json;
    for (FileCoverage* file: files) {
        files_json.push_back(file_json(*file));
    }
    json::Object document;
    document.emplace_back("files", json::Value(std::move(files_json)));
    json::Format format;
    format.pretty = true;
    format.indent = "  ";
    out << json::dump(json::Value(std::move(document)), format) << "\n";
}

// the source with the coverage.py prefixes (coverage.h): `>>>>>> ` ran, `!!!!! ` did not,
// `????? ` excluded by a pragma or not executable. The source is read through the loaders of the
// VM, so a frozen module is annotated too
void coverage_annotate(Coverage const& coverage, VM& vm, std::ostream& out,
                       std::vector<FileCoverage*> const& files) {
    for (FileCoverage* file: files) {
        std::string source = coverage.read_source(vm, file->file);
        if (source.empty()) {
            continue;
        }
        std::istringstream in(source);
        int                line = 0;
        out << "# " << file->file << "\n";
        for (std::string text; std::getline(in, text);) {
            line += 1;
            if (line == 1 && !text.empty() && text.back() == '\r') {
                text.pop_back();
            }
            char const* mark = "       ";
            if (file->is_excluded(line)) {
                mark = "????? ";
            } else if (std::binary_search(begin(file->lines), end(file->lines), line)) {
                mark = file->line_ran(line) ? ">>>>>> " : "!!!!! ";
            }
            out << mark << text << "\n";
        }
    }
}

void coverage_report(std::string const& format, Coverage const& coverage, VM& vm, std::ostream& out,
                     std::vector<std::string> const& include, std::vector<std::string> const& omit) {
    std::vector<FileCoverage*> files = coverage.reported(include, omit);
    if (format == "lcov") {
        coverage_lcov(coverage, out, files);
    } else if (format == "json") {
        coverage_json(coverage, out, files);
    } else if (format == "annotate") {
        coverage_annotate(coverage, vm, out, files);
    } else {
        coverage_text(coverage, vm, out, include, omit);
    }
}

// ---------------------------------------------------------------------------
// the compile time side
// ---------------------------------------------------------------------------

// the prototypes of the module `proto`, its nested ones included: a function of a module is a
// proto of its module, so the lines and the branches of the file are all of them
void collect_protos(Proto* proto, std::vector<Proto*>& out) {
    if (proto == nullptr) {
        return;
    }
    out.push_back(proto);
    for (Proto* child: proto->protos) {
        collect_protos(child, out);
    }
}

void VM::snapshot_coverage(std::string const& file, std::vector<Proto*> const& made) {
    if (coverage == nullptr) {
        return;
    }
    // the prototypes the VM holds for the file (VM::protos), and the ones of the runs the caller
    // passed (the prototypes of a run that is over are not in VM::protos any more)
    std::vector<Proto*> roots;
    for (Proto* module: made) {
        roots.push_back(module);
    }
    for (Proto* module: protos) {
        if (module != nullptr && module->source.find(file) != std::string::npos) {
            roots.push_back(module);
        }
    }
    std::vector<Proto*> all;
    for (Proto* module: roots) {
        collect_protos(module, all);
    }
    if (all.empty()) {
        return;
    }
    coverage->for_file(file).snapshot(all);
}

namespace {

// the kinds of the branches of the source (SourceBranch::kind)
enum SourceKind
{
    IfKind,   // the test of an `if`, of an `elif` or of a `while`
    ForKind,  // the iteration of a `for`
    AndKind,  // an operand of an `and` / `or` chain
    TestKind, // the test of a conditional expression
    CaseKind, // a case of a `match`
};

// the branches of the source of a block: one recursive walk, no statement is visited twice.
// Every statement whose value is an expression is walked, so an `and` of a `return`, of an
// augmented assignment or of an argument of a call is found too
void scan_branches(Array<StmtNode*> const& body, std::vector<SourceBranch>& out) {
    auto add = [&](int line, int kind) {
        if (line <= 0) {
            return;
        }
        SourceBranch branch;
        branch.line = line;
        branch.kind = kind;
        out.push_back(branch);
    };

    std::function<void(ExprNode*)> scan_expr = [&](ExprNode* expr) {
        if (expr == nullptr) {
            return;
        }
        switch (expr->kind) {
        case NodeKind::BoolOp: {
            // every operand after the first is a branch of its own: the chain stops at the first
            // false one (an `and`) or at the first true one (an `or`)
            BoolOp* op = cast<BoolOp>(expr);
            for (ExprNode* value: op->values) {
                if (value == expr) {
                    continue;
                }
                add(value == nullptr ? expr->lineno : value->lineno, AndKind);
                scan_expr(value);
            }
            scan_expr(op->values.empty() ? nullptr : op->values[0]);
            break;
        }
        case NodeKind::IfExp:
            add(cast<IfExp>(expr)->test == nullptr ? expr->lineno
                                                  : cast<IfExp>(expr)->test->lineno,
                TestKind);
            scan_expr(cast<IfExp>(expr)->body);
            scan_expr(cast<IfExp>(expr)->orelse);
            break;
        case NodeKind::UnaryOp:
            scan_expr(cast<UnaryOp>(expr)->operand);
            break;
        case NodeKind::Call: {
            Call* call = cast<Call>(expr);
            for (ExprNode* argument: call->args) {
                scan_expr(argument);
            }
            for (auto const& keyword: call->keywords) {
                scan_expr(keyword.value);
            }
            scan_expr(call->func);
            break;
        }
        default: break;
        }
    };

    std::function<void(Array<StmtNode*> const&)> scan = [&](Array<StmtNode*> const& block) {
        for (StmtNode* stmt: block) {
            if (stmt == nullptr) {
                continue;
            }
            switch (stmt->kind) {
            case NodeKind::If: {
                If* n = cast<If>(stmt);
                add(n->lineno, IfKind);
                scan_expr(n->test);
                for (std::size_t k = 0; k < n->tests.size(); k++) {
                    add(n->tests[k] == nullptr ? n->lineno : n->tests[k]->lineno, IfKind);
                    scan_expr(n->tests[k]);
                }
                scan(n->body);
                for (Array<StmtNode*> const& body: n->bodies) {
                    scan(body);
                }
                scan(n->orelse);
                break;
            }
            case NodeKind::While: {
                While* n = cast<While>(stmt);
                add(n->lineno, IfKind);
                scan_expr(n->test);
                scan(n->body);
                scan(n->orelse);
                break;
            }
            case NodeKind::For: {
                For* n = cast<For>(stmt);
                add(n->lineno, ForKind);
                scan_expr(n->iter);
                scan(n->body);
                scan(n->orelse);
                break;
            }
            case NodeKind::Match: {
                Match* n = cast<Match>(stmt);
                for (MatchCase const& case_: n->cases) {
                    add(case_.pattern == nullptr ? stmt->lineno : case_.pattern->lineno, CaseKind);
                    scan_expr(case_.guard.has_value() ? case_.guard.value() : nullptr);
                    scan(case_.body);
                }
                break;
            }
            case NodeKind::Try: {
                Try* n = cast<Try>(stmt);
                scan(n->body);
                for (ExceptHandler const& handler: n->handlers) {
                    scan(handler.body);
                }
                scan(n->orelse);
                scan(n->finalbody);
                break;
            }
            case NodeKind::With:
                scan(cast<With>(stmt)->body);
                break;
            case NodeKind::FunctionDef:
                scan(cast<FunctionDef>(stmt)->body);
                break;
            case NodeKind::ClassDef:
                scan(cast<ClassDef>(stmt)->body);
                break;
            default: break;
            }

            // the expressions of the statement: an `and` of a `return`, of an augmented
            // assignment or of an argument of a call is a branch of its own
            switch (stmt->kind) {
            case NodeKind::Expr:
                scan_expr(cast<Expr>(stmt)->value);
                break;
            case NodeKind::Assign:
                scan_expr(cast<Assign>(stmt)->value);
                break;
            case NodeKind::AugAssign:
                scan_expr(cast<AugAssign>(stmt)->value);
                break;
            case NodeKind::AnnAssign:
                scan_expr(cast<AnnAssign>(stmt)->value.has_value() ? cast<AnnAssign>(stmt)->value.value()
                                                                  : nullptr);
                break;
            case NodeKind::Return:
                scan_expr(cast<Return>(stmt)->value.has_value() ? cast<Return>(stmt)->value.value()
                                                                : nullptr);
                break;
            case NodeKind::Assert:
                scan_expr(cast<Assert>(stmt)->test);
                break;
            case NodeKind::Delete:
            case NodeKind::Import:
            case NodeKind::ImportFrom:
            case NodeKind::Pass:
            case NodeKind::Break:
            case NodeKind::Continue:
            case NodeKind::Global:
            case NodeKind::Nonlocal:
                break;
            default: break;
            }
        }
    };
    scan(body);
}

// the `# pragma: no cover` comments of the module: a statement whose comment holds it is
// excluded, on a `def`, a `class` or a compound statement its whole block is
void scan_pragmas(Array<StmtNode*> const& body, std::vector<LineRange>& out) {
    // `# pragma: no cover` and nothing but that: a comment that only mentions the two words is not
    // a pragma (a `# no cover for pragma:` is not one either)
    auto has_pragma = [](StmtNode* stmt) {
        Comment* comment = stmt->comment;
        if (comment == nullptr || comment->comment.size() == 0) {
            return false;
        }
        std::string text(comment->comment.data(), comment->comment.size());
        return std::regex_match(text, std::regex(R"(\s*pragma:\s*no cover\s*)"));
    };
    auto block_end = [](StmtNode* stmt) {
        int end = stmt->end_lineno.has_value() ? stmt->end_lineno.value() : stmt->lineno;
        return end < stmt->lineno ? stmt->lineno : end;
    };

    std::function<void(Array<StmtNode*> const&)> scan = [&](Array<StmtNode*> const& block) {
        for (StmtNode* stmt: block) {
            if (stmt == nullptr) {
                continue;
            }
            bool const compound = stmt->kind == NodeKind::FunctionDef || stmt->kind == NodeKind::ClassDef ||
                                  stmt->kind == NodeKind::If || stmt->kind == NodeKind::While ||
                                  stmt->kind == NodeKind::For || stmt->kind == NodeKind::Try ||
                                  stmt->kind == NodeKind::With || stmt->kind == NodeKind::Match;
            if (has_pragma(stmt)) {
                LineRange range;
                range.begin = stmt->lineno;
                range.end   = compound ? block_end(stmt) : stmt->lineno;
                if (range.begin > 0) {
                    out.push_back(range);
                }
                if (!compound) {
                    continue;
                }
            }
            switch (stmt->kind) {
            case NodeKind::If: {
                If* n = cast<If>(stmt);
                scan(n->body);
                for (Array<StmtNode*> const& body: n->bodies) {
                    scan(body);
                }
                scan(n->orelse);
                break;
            }
            case NodeKind::While:
                scan(cast<While>(stmt)->body);
                scan(cast<While>(stmt)->orelse);
                break;
            case NodeKind::For:
                scan(cast<For>(stmt)->body);
                scan(cast<For>(stmt)->orelse);
                break;
            case NodeKind::Try: {
                Try* n = cast<Try>(stmt);
                scan(n->body);
                for (ExceptHandler const& handler: n->handlers) {
                    scan(handler.body);
                }
                scan(n->orelse);
                scan(n->finalbody);
                break;
            }
            case NodeKind::With:
                scan(cast<With>(stmt)->body);
                break;
            case NodeKind::Match:
                for (MatchCase const& case_: cast<Match>(stmt)->cases) {
                    scan(case_.body);
                }
                break;
            case NodeKind::FunctionDef:
                scan(cast<FunctionDef>(stmt)->body);
                break;
            case NodeKind::ClassDef:
                scan(cast<ClassDef>(stmt)->body);
                break;
            default: break;
            }
        }
    };
    scan(body);
}

}  // namespace

void scan_coverage_source(VM& vm, std::string const& file, lython::Module* mod, CoverageSource& out) {
    (void)vm;
    (void)file;
    if (mod == nullptr) {
        return;
    }
    out.branches.clear();
    scan_branches(mod->body, out.branches);
    std::stable_sort(out.branches.begin(), out.branches.end(), source_before);

    out.excluded.clear();
    scan_pragmas(mod->body, out.excluded);
    std::stable_sort(out.excluded.begin(), out.excluded.end(),
                     [](LineRange const& a, LineRange const& b) { return a.begin < b.begin; });
}

void record_coverage_source(VM& vm, std::string const& file, CoverageSource const& source) {
    FileCoverage& record = vm.coverage->for_file(file);
    // the source is read once per compilation: a recompile of the same file (an import, a second
    // run) does not add the same branches and ranges twice
    record.source_branches = source.branches;
    record.excluded        = source.excluded;
    std::stable_sort(record.excluded.begin(), record.excluded.end(),
                     [](LineRange const& a, LineRange const& b) { return a.begin < b.begin; });
}

}  // namespace rvm
}  // namespace lython