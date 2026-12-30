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
#include <set>
#include <sstream>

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
    }
    return false;
}

// the file is omitted by default: the standard library (library.h), the pseudo files and the
// bootstrap of the threads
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
    return a.pc < b.pc;
}

bool source_before(SourceBranch const& a, SourceBranch const& b) {
    if (a.line != b.line) {
        return a.line < b.line;
    }
    return a.kind < b.kind;
}

}  // namespace

// ---------------------------------------------------------------------------
// ProtoCoverage
// ---------------------------------------------------------------------------

void ProtoCoverage::mark(int pc) {
    if (pc < 0 || pc >= int(executed.size()) * 64) {
        return;
    }
    std::size_t word = std::size_t(pc) / 64;
    if (word >= executed.size()) {
        executed.resize(word + 1, 0);
    }
    executed[word] |= uint64_t(1) << (pc % 64);
}

void ProtoCoverage::mark_branch(int pc, bool jumped) {
    if (pc < 0 || pc >= int(branch_of.size())) {
        return;
    }
    int index = branch_of[std::size_t(pc)];
    if (index < 0 || index >= int(taken.size()) * 64) {
        return;
    }
    // two bits per branch: the side that ran, the jump side in the even bit and the fallthrough
    // one in the odd one. `jumped` says which side the VM took; which of the two is the jump side
    // is the compiler's (ProtoBranch::taken_jump)
    std::size_t bit = std::size_t(index) * 2 + (jumped ? 0 : 1);
    if (bit / 64 >= taken.size()) {
        taken.resize(bit / 64 + 1, 0);
    }
    taken[bit / 64] |= uint64_t(1) << (bit % 64);
}

void ProtoCoverage::merge(ProtoCoverage const& other) {
    if (executed.size() < other.executed.size()) {
        executed.resize(other.executed.size(), 0);
    }
    for (std::size_t i = 0; i < other.executed.size(); i++) {
        executed[i] |= other.executed[i];
    }
    if (taken.size() < other.taken.size()) {
        taken.resize(other.taken.size(), 0);
    }
    for (std::size_t i = 0; i < other.taken.size(); i++) {
        taken[i] |= other.taken[i];
    }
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

void FileCoverage::merge(FileCoverage const& other) {
    // the lines
    std::set<int> seen(begin(this->lines), end(this->lines));
    for (int line: other.lines) {
        seen.insert(line);
    }
    std::vector<int> merged;
    merged.reserve(seen.size());
    for (int line: seen) {
        merged.push_back(line);
    }
    this->lines = std::move(merged);

    // the branches: the ones of the same line are the same branch. The pc is not a key here: the
    // thread of a file recompiles the main module in its own VM, so its pcs are other ones while
    // its lines and its order are the same. A line holds one branch of the source, and a line the
    // compiled code has two branches on (an `and` of one line) keeps both
    std::vector<ProtoBranch> merged_branches;
    for (ProtoBranch const& branch: branches) {
        merged_branches.push_back(branch);
    }
    for (ProtoBranch const& branch: other.branches) {
        // the branch of `other` that has the same line and the same side of the test: the pcs of
        // the two VMs differ, the line and the order do not
        ProtoBranch* kept = nullptr;
        for (ProtoBranch& candidate: merged_branches) {
            if (candidate.line == branch.line &&
                (candidate.taken_jump == branch.taken_jump ||
                 candidate.taken_fallthrough == branch.taken_fallthrough)) {
                kept = &candidate;
                break;
            }
        }
        if (kept != nullptr) {
            // the loop back edges are recorded per VM: a branch is partial only when it never ran
            // on either side, so a side that ran stays taken
            kept->taken_jump         = kept->taken_jump || branch.taken_jump;
            kept->taken_fallthrough  = kept->taken_fallthrough || branch.taken_fallthrough;
            kept->folded_jump        = kept->folded_jump || branch.folded_jump;
            kept->folded_fallthrough = kept->folded_fallthrough || branch.folded_fallthrough;
            kept->loop               = kept->loop || branch.loop;
            continue;
        }
        merged_branches.push_back(branch);
    }
    std::stable_sort(merged_branches.begin(), merged_branches.end(), branch_before);
    branches = std::move(merged_branches);
    // the pragmas and the branches of the source: the union of the ranges / the set of the lines
    for (LineRange const& range: other.excluded) {
        excluded.push_back(range);
    }
    std::stable_sort(excluded.begin(), excluded.end(),
                     [](LineRange const& a, LineRange const& b) { return a.begin < b.begin; });
    source_branches.insert(source_branches.end(), other.source_branches.begin(),
                           other.source_branches.end());
    std::stable_sort(source_branches.begin(), source_branches.end(), source_before);

    // the recordings of the prototypes
    protos.insert(protos.end(), other.protos.begin(), other.protos.end());
}

// the recording of a prototype: null when the VM that compiled it is gone
static ProtoCoverage const* coverage_of(Proto* proto) {
    return proto == nullptr ? nullptr : &proto->cov;
}

// the bit of the instruction `pc` of `proto`
static bool instruction_ran(Proto* proto, int pc) {
    ProtoCoverage const* cov = coverage_of(proto);
    if (cov == nullptr || pc < 0 || pc >= int(cov->executed.size()) * 64) {
        return false;
    }
    return (cov->executed[std::size_t(pc) / 64] >> (pc % 64)) & 1;
}

// the bit of the branch `index` of `proto`: the side that ran
static bool branch_ran(Proto* proto, int index, bool jump_side) {
    ProtoCoverage const* cov = coverage_of(proto);
    if (cov == nullptr || index < 0 || index * 2 >= int(cov->taken.size()) * 64) {
        return false;
    }
    std::size_t bit = std::size_t(index) * 2 + (jump_side ? 0 : 1);
    return (cov->taken[bit / 64] >> (bit % 64)) & 1;
}

// the recording of a branch: the side that ran, read from the prototype of the file
static bool side_ran(FileCoverage const& file, int pc, bool jump_side);

std::vector<ProtoBranch> FileCoverage::all_branches() const {
    std::vector<ProtoBranch> out;
    // the record of the branches of this file: the branches of the prototypes of the VMs that ran
    // it, one per line and per side of the test (the pcs of two VMs differ, their lines and their
    // order do not: a line the compiled code has two branches on keeps both)
    std::vector<ProtoBranch> merged;
    for (Proto* proto: protos) {
        ProtoCoverage const* cov = coverage_of(proto);
        if (cov == nullptr) {
            continue;
        }
        for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
            int line = proto->lines[pc];
            if (line <= 0) {
                continue;
            }
            int index = cov->branch_of[pc];
            if (index < 0) {
                continue;
            }
            // the test of a loop runs again on every iteration, so its bit says whether that side
            // ever ran: an empty `for` ran its test once and never its body
            bool jump  = branch_ran(proto, index, true);
            bool fallthrough = branch_ran(proto, index, false);
            // a line the compiled code has two branches on (an `and` of one line) keeps both: the
            // two branches of a line are told apart by the side that ran, so a branch is merged
            // into the one of the line that has the same side
            ProtoBranch* kept = nullptr;
            for (ProtoBranch& candidate: merged) {
                if (candidate.line != line) {
                    continue;
                }
                if (candidate.taken_jump == jump || candidate.taken_fallthrough == fallthrough) {
                    kept = &candidate;
                    break;
                }
            }            if (kept != nullptr) {
                kept->taken_jump = kept->taken_jump || jump;
                kept->taken_fallthrough = kept->taken_fallthrough || fallthrough;
                continue;
            }
            ProtoBranch branch;
            branch.pc                = int(pc);
            branch.line              = line;
            branch.taken_jump        = jump;
            branch.taken_fallthrough = fallthrough;
            merged.push_back(branch);
        }
    }
    std::stable_sort(merged.begin(), merged.end(), branch_before);
    for (ProtoBranch const& branch: merged) {
        out.push_back(branch);
    }

    // the branches of the source that the compiled code has none of: the folding removed them.
    // The rule is the one the compiler applies to the side the lowering did not compile
    // (Compiler::close_branch): a source branch whose line has no instruction at all was folded
    // away with its whole statement; a source branch on a line the compiled code still runs is a
    // branch the compiler describes (an `and` of a test that survived, a `match` case), so its
    // compiled branch is the one reported
    std::set<int> compiled_lines;
    for (Proto* proto: protos) {
        for (int line: proto->lines) {
            if (line > 0) {
                compiled_lines.insert(line);
            }
        }
    }
    // the branches of the source are matched with the compiled ones by line: a line the compiled
    // code has no instruction on is a line the folding removed entirely
    std::vector<SourceBranch> folded;
    for (SourceBranch const& source: source_branches) {
        if (compiled_lines.count(source.line) != 0) {
            continue;
        }
        SourceBranch copy = source;
        // the folding removed the whole statement: neither side of its branch was compiled
        copy.folded_jump        = true;
        copy.folded_fallthrough = true;
        folded.push_back(copy);
    }
    std::stable_sort(folded.begin(), folded.end(), source_before);
    // one branch per line: the report shows the branches of the source, and a line holds one test
    std::set<int> folded_lines;
    for (SourceBranch const& source: folded) {
        if (!folded_lines.insert(source.line).second) {
            continue;
        }
        ProtoBranch branch;
        branch.line              = source.line;
        branch.pc                = source.line;  // sorted with the compiled ones by line
        branch.folded_jump       = source.folded_jump;
        branch.folded_fallthrough = source.folded_fallthrough;
        out.push_back(branch);
    }
    std::stable_sort(out.begin(), out.end(), branch_before);
    return out;
}

std::vector<int> FileCoverage::all_lines() const {
    std::set<int> out;
    for (int line: lines) {
        if (!is_excluded(line)) {
            out.insert(line);
        }
    }
    return std::vector<int>(out.begin(), out.end());
}

bool FileCoverage::line_ran(int line) const {
    for (Proto* proto: protos) {
        ProtoCoverage const* cov = coverage_of(proto);
        if (cov == nullptr) {
            continue;
        }
        for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
            if (proto->lines[pc] != line) {
                continue;
            }
            if (instruction_ran(proto, int(pc))) {
                return true;
            }
        }
    }
    return false;
}

// the two sides of a branch: the ones that never ran, in the order of the source. A side the
// folding removed is not "missed": the compiler emitted neither side of it
static std::vector<bool> missing_sides(ProtoBranch const& branch) {
    std::vector<bool> out;
    if (branch.folded_jump && branch.folded_fallthrough) {
        return out;
    }
    if (!branch.taken_jump) {
        out.push_back(true);
    }
    if (!branch.taken_fallthrough) {
        out.push_back(false);
    }
    return out;
}

// the recording of a branch: the side that ran, read from the prototype of the file
static bool side_ran(FileCoverage const& file, int pc, bool jump_side) {
    for (Proto* proto: file.protos) {
        ProtoCoverage const* cov = coverage_of(proto);
        if (cov == nullptr || pc < 0 || pc >= int(cov->branch_of.size())) {
            continue;
        }
        int index = cov->branch_of[std::size_t(pc)];
        if (index < 0) {
            continue;
        }
        return branch_ran(proto, index, jump_side);
    }
    return false;
}

std::vector<std::string> FileCoverage::missing_branches() const {
    std::vector<std::string> out;
    for (ProtoBranch const& branch: all_branches()) {
        // the folded-away sides of a branch left no code at all: they are not "missed"
        if (branch.folded_jump && branch.folded_fallthrough) {
            continue;
        }
        for (bool side: missing_sides(branch)) {
            out.push_back("line " + std::to_string(branch.line) + ": never jumped " +
                          (side ? "to the body" : "past the test"));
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
    std::size_t out = 0;
    for (ProtoBranch const& branch: all_branches()) {
        if (!missing_sides(branch).empty()) {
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
    std::lock_guard<std::mutex> lock(mutex);
    if (FileCoverage* found = find_file(file)) {
        return *found;
    }
    auto coverage    = std::make_shared<FileCoverage>();
    coverage->file   = file;
    files.push_back(coverage);
    return *coverage;
}

FileCoverage* Coverage::find_file(std::string const& file) const {
    for (auto const& coverage: files) {
        if (coverage->file == file) {
            return coverage.get();
        }
    }
    return nullptr;
}

void Coverage::merge(Coverage const& other) {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto const& coverage: other.files) {
        if (FileCoverage* found = find_file(coverage->file)) {
            found->merge(*coverage);
            continue;
        }
        auto copy = std::make_shared<FileCoverage>(*coverage);
        files.push_back(copy);
    }
}

std::vector<FileCoverage*> Coverage::reported(std::vector<std::string> const& include,
                                              std::vector<std::string> const& omit) const {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<FileCoverage*> out;
    for (auto const& coverage: files) {
        if (!include.empty() && !any_glob(include, coverage->file)) {
            continue;
        }
        if (any_glob(omit, coverage->file) || default_omitted(coverage->file)) {
            continue;
        }
        out.push_back(coverage.get());
    }
    return out;
}

std::string Coverage::read_source(VM& vm, std::string const& file) const {
    std::string text;
    if (vm.read_source(file, text)) {
        return text;
    }
    return std::string();
}

// ---------------------------------------------------------------------------
// the reports
// ---------------------------------------------------------------------------

CoverageReport coverage_report_kind(std::string const& name) {
    if (name == "lcov") {
        return CoverageReport::Lcov;
    }
    if (name == "json") {
        return CoverageReport::Json;
    }
    if (name == "annotate") {
        return CoverageReport::Annotate;
    }
    return CoverageReport::Text;  // `text` and an unknown name: the summary of the ticket
}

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

// the source text of a file, one line per element (the last one may be empty: a trailing newline)
std::vector<std::string> split_lines(std::string const& text) {
    std::vector<std::string> out;
    std::size_t              start = 0;
    for (;;) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            out.push_back(text.substr(start));
            break;
        }
        out.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    if (text.empty() || text.back() == '\n') {
        out.push_back(std::string());
    }
    return out;
}

}  // namespace

void coverage_text(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include, std::vector<std::string> const& omit,
                   bool missing) {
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
        std::size_t              partial  = file->partial_count();
        totals.add(*file);
        body << std::left << std::setw(int(width)) << file->file << std::right << std::setw(8)
             << file->statements() << std::setw(7) << file->missed() << std::setw(9)
             << branches.size() << std::setw(10) << partial << std::setw(8) << std::to_string(file->percent())
             << "%\n";

        if (!missing) {
            continue;
        }
        std::vector<std::string> lines;
        for (ProtoBranch const& branch: branches) {
            std::vector<bool> missing = missing_sides(branch);
            if (missing.empty()) {
                continue;
            }
            // a branch the folding removed is not looked up: no prototype holds it
            if (!branch.folded_jump && !branch.folded_fallthrough) {
                // the prototype that holds the branch is found by its pc: two prototypes of the
                // same file can hold the same branch (a thread recompiles the main module), and a
                // prototype whose pc is not this branch answers nothing
                int pc = branch.pc;
                for (Proto* proto: file->protos) {
                    ProtoCoverage const* cov = coverage_of(proto);
                    if (cov == nullptr || pc < 0 || pc >= int(cov->branch_of.size())) {
                        continue;
                    }
                    int index = cov->branch_of[std::size_t(pc)];
                    if (index < 0) {
                        continue;
                    }
                    // a side that ran in any prototype is not missing
                    if (branch_ran(proto, index, true)) {
                        missing[0] = false;
                    }
                    if (branch_ran(proto, index, false)) {
                        missing[1] = false;
                    }
                }
            }
            for (std::size_t i = 0; i < missing.size(); i++) {
                if (missing[i]) {
                    lines.push_back("  line " + std::to_string(branch.line) + ": never jumped " +
                                    (i == 0 ? "to the body" : "past the test"));
                }
            }
        }
        if (!lines.empty()) {
            gaps.emplace_back(file->file, std::move(lines));
        }
    }

    out << std::left << std::setw(int(width)) << "Name" << std::right << std::setw(8) << "Stmts"
        << std::setw(7) << "Miss" << std::setw(9) << "Branch" << std::setw(10) << "Partial"
        << std::setw(8) << "Cover" << "\n";
    out << body.str();
    out << std::left << std::setw(int(width)) << "TOTAL" << std::right << std::setw(8) << totals.statements
        << std::setw(7) << totals.missed << std::setw(9) << totals.branches << std::setw(10) << totals.partial
        << std::setw(8) << std::to_string(totals.percent()) << "%\n";

    for (auto const& [file, lines]: gaps) {
        out << file << ":\n";
        for (std::string const& line: lines) {
            out << line << "\n";
        }
    }
}

void coverage_lcov(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include, std::vector<std::string> const& omit) {
    for (FileCoverage* file: coverage.reported(include, omit)) {
        std::vector<int>          lines    = file->all_lines();
        std::vector<ProtoBranch>  branches = file->all_branches();
        std::size_t               hit      = 0;
        std::size_t               branch_found = 0;
        std::size_t               branch_hit   = 0;

        out << "SF:" << file->file << "\n";
        // every line the instructions of the file are on, covered or not (the pragmas excluded)
        for (int line: lines) {
            bool ran = file->line_ran(line);
            hit += ran ? 1 : 0;
            out << "DA:" << line << "," << (ran ? 1 : 0) << "\n";
        }
        // one record per side of a branch: the jump side first, the fallthrough one after it
        std::map<int, int> per_line;
        for (ProtoBranch const& branch: branches) {
            int number = per_line[branch.line]++;
            for (int side = 0; side < 2; side++) {
                bool jumped = side == 0;
                bool taken  = jumped ? branch.taken_jump : branch.taken_fallthrough;
                // a side the folding removed has no compiled code: it is never taken
                branch_found += 1;
                branch_hit += taken ? 1 : 0;
                out << "BRDA:" << branch.line << ",0," << number << "," << (taken ? 1 : 0) << "\n";
            }
        }
        out << "LF:" << lines.size() << "\n";
        out << "LH:" << hit << "\n";
        out << "BRF:" << branch_found << "\n";
        out << "BRH:" << branch_hit << "\n";
        out << "end_of_record\n";
    }
}

void coverage_json(Coverage const& coverage, VM& vm, std::ostream& out,
                   std::vector<std::string> const& include, std::vector<std::string> const& omit) {
    json::Array files;
    for (FileCoverage* file: coverage.reported(include, omit)) {
        std::vector<int>         lines    = file->all_lines();
        std::vector<ProtoBranch> branches = file->all_branches();

        json::Array line_json;
        for (int line: lines) {
            line_json.push_back(json::Value(file->line_ran(line) ? 1 : 0));
        }

        json::Array branch_json;
        for (ProtoBranch const& branch: branches) {
            json::Object members;
            members.emplace_back("line", json::Value(branch.line));
            members.emplace_back("jump", json::Value(branch.taken_jump ? 1 : 0));
            members.emplace_back("fallthrough", json::Value(branch.taken_fallthrough ? 1 : 0));
            members.emplace_back("folded_jump", json::Value(branch.folded_jump));
            members.emplace_back("folded_fallthrough", json::Value(branch.folded_fallthrough));
            branch_json.push_back(json::Value(std::move(members)));
        }

        json::Object members;
        members.emplace_back("file", json::Value(file->file));
        members.emplace_back("statements", json::Value(int64_t(file->statements())));
        members.emplace_back("missed", json::Value(int64_t(file->missed())));
        members.emplace_back("branches", json::Value(int64_t(branches.size())));
        members.emplace_back("partial", json::Value(int64_t(file->partial_count())));
        members.emplace_back("percent", json::Value(file->percent()));
        members.emplace_back("lines", json::Value(std::move(line_json)));
        members.emplace_back("branches", json::Value(std::move(branch_json)));
        files.push_back(json::Value(std::move(members)));
    }

    json::Format format;
    format.pretty = true;
    format.indent = "  ";
    out << json::dump(json::Value(std::move(files)), format) << "\n";
}

void coverage_annotate(Coverage const& coverage, VM& vm, std::ostream& out,
                       std::vector<std::string> const& include, std::vector<std::string> const& omit) {
    for (FileCoverage* file: coverage.reported(include, omit)) {
        std::string text = coverage.read_source(vm, file->file);
        if (text.empty()) {
            out << "# " << file->file << ": no source\n";
            continue;
        }
        std::vector<int>         lines    = file->all_lines();
        std::vector<ProtoBranch> branches = file->all_branches();

        std::vector<std::string> source = split_lines(text);
        out << file->file << "\n";
        for (int line: lines) {
            if (line < 1 || line > int(source.size())) {
                continue;
            }
            std::string const& text_line = source[std::size_t(line) - 1];
            // a line with a branch that never ran is partial (`????? `), the others are covered
            // or missed; the lines the pragmas exclude are not reported at all
            bool partial = false;
            for (ProtoBranch const& branch: branches) {
                if (branch.line == line && !missing_sides(branch).empty()) {
                    partial = true;
                }
            }
            char const* mark = partial ? "????? " : (file->line_ran(line) ? ">>>>>> " : "!!!!! ");
            out << mark << text_line << "\n";
        }
    }
}

// ---------------------------------------------------------------------------
// the compile time side
// ---------------------------------------------------------------------------

// the prototypes of the module `proto`, its nested ones included (a function of the module is a
// proto of its module: the lines and the branches of the file are all of them)
void collect_protos(Proto* proto, std::vector<Proto*>& out) {
    if (proto == nullptr) {
        return;
    }
    out.push_back(proto);
    for (Proto* child: proto->protos) {
        collect_protos(child, out);
    }
}

void collect_coverage(VM& vm, std::string const& file, std::vector<Proto*> const& protos) {
    FileCoverage& record = vm.coverage->for_file(file);
    std::vector<Proto*> all;
    for (Proto* proto: protos) {
        collect_protos(proto, all);
    }
    for (Proto* proto: all) {
        record.protos.push_back(proto);
        for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
            int line = proto->lines[pc];
            if (line > 0) {
                record.lines.push_back(line);
            }
        }
    }
    std::sort(record.lines.begin(), record.lines.end());
    record.lines.erase(std::unique(record.lines.begin(), record.lines.end()), record.lines.end());
}

void collect_file_coverage(VM& vm, std::string const& file, std::vector<Proto*> const& made) {
    if (vm.coverage == nullptr) {
        return;
    }
    FileCoverage& record = vm.coverage->for_file(file);
    // the prototypes the record does not read yet: the ones `made` (the prototypes of a run that
    // is over, threads.cpp), then the ones this VM still holds for the file (the threads recompile
    // the main module in their own VM, their protos are not in VM::protos of the parent)
    std::vector<Proto*> roots;
    for (Proto* proto: made) {
        roots.push_back(proto);
    }
    for (Proto* module: vm.protos) {
        roots.push_back(module);
    }
    for (Proto* module: roots) {
        if (module == nullptr || module->source.find(file) == std::string::npos) {
            continue;
        }
        std::vector<Proto*> all;
        collect_protos(module, all);
        for (Proto* proto: all) {
            if (std::find(record.protos.begin(), record.protos.end(), proto) != record.protos.end()) {
                continue;
            }
            record.protos.push_back(proto);
            for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
                int line = proto->lines[pc];
                if (line > 0) {
                    record.lines.push_back(line);
                }
            }
            // the branches of this prototype, read with the pc of their instruction: the merge of
            // two VMs of the same file is by source line, and the pc of a prototype is not the pc
            // of another one (the thread recompiles the main module)
            ProtoCoverage const* cov = coverage_of(proto);
            if (cov == nullptr) {
                continue;
            }
            for (std::size_t pc = 0; pc < proto->lines.size(); pc++) {
                int line = proto->lines[pc];
                if (line <= 0) {
                    continue;
                }
                int index = cov->branch_of[pc];
                if (index < 0) {
                    continue;
                }
                bool jump  = branch_ran(proto, index, true);
                bool fallthrough = branch_ran(proto, index, false);
                // a line the compiled code has two branches on (an `and` of one line) keeps both:
                // the two branches of a line are told apart by the side that ran, so a branch is
                // merged into the one of the line that has the same side
                bool already = false;
                for (ProtoBranch& kept: record.branches) {
                    if (kept.line == line && (kept.taken_jump == jump ||
                                              kept.taken_fallthrough == fallthrough)) {
                        already = true;
                        kept.taken_jump = kept.taken_jump || jump;
                        kept.taken_fallthrough = kept.taken_fallthrough || fallthrough;
                        break;
                    }
                }
                if (already) {
                    continue;
                }
                ProtoBranch copy;
                copy.pc                = int(pc);
                copy.line              = line;
                copy.taken_jump        = jump;
                copy.taken_fallthrough = fallthrough;
                record.branches.push_back(copy);
            }
        }
    }
    std::sort(record.lines.begin(), record.lines.end());
    record.lines.erase(std::unique(record.lines.begin(), record.lines.end()), record.lines.end());
}

namespace {

// the kinds of the branches of the source (SourceBranch::kind)
enum SourceKind
{
    IfKind,    // the test of an `if`, of an `elif` or of a `while`
    ForKind,   // the iteration of a `for`
    AndKind,   // an operand of an `and` / `or` chain
    TestKind,  // the test of a conditional expression
    CaseKind,  // a case of a `match`
};

// the statements of a block, the bodies of the compound ones included
void statements_of(Array<StmtNode*> const& body, std::vector<StmtNode*>& out) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        out.push_back(stmt);
        switch (stmt->kind) {
        case NodeKind::If: {
            If* n = cast<If>(stmt);
            statements_of(n->body, out);
            statements_of(n->orelse, out);
            for (Array<StmtNode*>& block: n->bodies) {
                statements_of(block, out);
            }
            break;
        }
        case NodeKind::While:
            statements_of(cast<While>(stmt)->body, out);
            statements_of(cast<While>(stmt)->orelse, out);
            break;
        case NodeKind::For:
            statements_of(cast<For>(stmt)->body, out);
            statements_of(cast<For>(stmt)->orelse, out);
            break;
        case NodeKind::Try:
            statements_of(cast<Try>(stmt)->body, out);
            break;
        case NodeKind::FunctionDef:
            statements_of(cast<FunctionDef>(stmt)->body, out);
            break;
        case NodeKind::ClassDef:
            statements_of(cast<ClassDef>(stmt)->body, out);
            break;
        default: break;
        }
    }
}

// the branches of the source `mod`: the tests of the if / while / for statements, the operands of
// the `and` / `or` chains, the test of a conditional expression, the cases of a `match`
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
            BoolOp* op = cast<BoolOp>(expr);
            for (ExprNode* value: op->values) {
                add(value == nullptr ? expr->lineno : value->lineno, AndKind);
                scan_expr(value);
            }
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
        default: break;
        }
    };
    std::function<void(Array<StmtNode*> const&)> scan = [&](Array<StmtNode*> const& block) {
        std::vector<StmtNode*> stmts;
        statements_of(block, stmts);
        for (StmtNode* stmt: stmts) {
            switch (stmt->kind) {
            case NodeKind::If:
                add(stmt->lineno, IfKind);
                scan_expr(cast<If>(stmt)->test);
                scan(cast<If>(stmt)->body);
                scan(cast<If>(stmt)->orelse);
                break;
            case NodeKind::While:
                add(stmt->lineno, IfKind);
                scan_expr(cast<While>(stmt)->test);
                scan(cast<While>(stmt)->body);
                break;
            case NodeKind::For:
                add(stmt->lineno, ForKind);
                scan(cast<For>(stmt)->body);
                break;
            case NodeKind::Match:
                scan(cast<Match>(stmt)->cases.empty() ? Array<StmtNode*>()
                                                      : cast<Match>(stmt)->cases[0].body);
                break;
            case NodeKind::Expr:
                scan_expr(cast<Expr>(stmt)->value);
                break;
            case NodeKind::Assign:
                scan_expr(cast<Assign>(stmt)->value);
                break;
            default: break;
            }
        }
    };
    scan(body);
}

// the `# pragma: no cover` comments of the module: a statement whose comment holds it is excluded,
// on a `def`, a `class` or an `if` its whole block is
void scan_pragmas(Array<StmtNode*> const& body, std::vector<LineRange>& out) {
    auto has_pragma = [](StmtNode* stmt) {
        Comment* comment = stmt->comment;
        if (comment == nullptr || comment->comment.size() == 0) {
            return false;
        }
        std::string text(comment->comment.data(), comment->comment.size());
        return text.find("no cover") != std::string::npos;
    };
    auto block_end = [&](StmtNode* stmt) {
        int end = stmt->end_lineno.has_value() ? stmt->end_lineno.value() : stmt->lineno;
        if (end < stmt->lineno) {
            end = stmt->lineno;
        }
        return end;
    };

    std::vector<StmtNode*> stmts;
    statements_of(body, stmts);
    for (StmtNode* stmt: stmts) {
        if (!has_pragma(stmt)) {
            continue;
        }
        bool block = stmt->kind == NodeKind::FunctionDef || stmt->kind == NodeKind::ClassDef ||
                     stmt->kind == NodeKind::If || stmt->kind == NodeKind::While ||
                     stmt->kind == NodeKind::For || stmt->kind == NodeKind::Try ||
                     stmt->kind == NodeKind::With;
        LineRange range;
        range.begin = stmt->lineno;
        range.end   = block ? block_end(stmt) : stmt->lineno;
        if (range.begin > 0) {
            out.push_back(range);
        }
    }
}

}  // namespace

void scan_coverage_source(VM& vm, std::string const& file, lython::Module* mod, CoverageSource& out) {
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
    record.source_branches.insert(record.source_branches.end(), source.branches.begin(),
                                  source.branches.end());
    record.excluded.insert(record.excluded.end(), source.excluded.begin(), source.excluded.end());
    std::stable_sort(record.excluded.begin(), record.excluded.end(),
                     [](LineRange const& a, LineRange const& b) { return a.begin < b.begin; });
}

}  // namespace rvm
}  // namespace lython