#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "revision_data.h"
#include "rvm/coverage.h"
#include "rvm/vm.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace lython;

// The line and branch coverage of the register VM (src/rvm/coverage.h): a program runs with
// `vm.coverage` set and the text report of the run is compared with the expected file of the
// program (tests/coverage/<name>.txt).
//
// The programs are **not** under tests/rvm/: every tests/rvm/*.py is compared against the output
// of CPython and spawns five ctests (rvm, rvm_gc_stress, rvm_no_fold, rvm_core, sema). The
// coverage programs are compared against their own report, so they live in tests/coverage/.
//
// The report shows the path the program ran under, which depends on the checkout: the expected
// files hold it relative to the source tree, so the test runs the program under that relative
// path (from the source directory) and the report is compared as it is.

namespace {

std::filesystem::path const coverage_folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "coverage";

std::string read_file(std::filesystem::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// the text of a report, every line without its trailing spaces and its carriage return: a line of
// a report ends with the column the width of the names leaves, and an expected file that holds it
// with CRLF would hide the difference
std::string trim_lines(std::string const& text) {
    std::vector<std::string> out;
    std::istringstream       in(text);
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) {
            line.pop_back();
        }
        out.push_back(line);
    }
    std::string joined;
    for (std::string const& line: out) {
        joined += line + "\n";
    }
    return joined;
}

// the report of one program in one of the formats (`text`, `lcov`, `json`, `annotate`): one VM,
// its own coverage, the report of that run only
std::string report_of(std::string const& name, std::string const& format, std::size_t argc = 1) {
    // the path the program runs under: the one the expected report holds, relative to the source
    // tree (the report shows the path of the run, and a ctest runs from the build directory)
    std::string const path    = "tests/coverage/" + name + ".py";
    std::string const source  = (coverage_folder / (name + ".py")).string();
    std::string const code    = read_file(source);
    REQUIRE(code.empty() == false);
    rvm::VM vm;
    vm.coverage = std::make_shared<rvm::Coverage>();
    vm.argv.push_back(name);
    // the programs read `len(sys.argv)`: the extra arguments are what makes their calls
    // non-constant, so the folding does not run them at compile time. The first argument of a
    // program is its own name, so `argc` is the number of arguments the program sees
    for (std::size_t i = 1; i < argc; i++) {
        vm.argv.push_back(std::to_string(i));
    }
    rvm::RunResult result = vm.run_source(code, path);
    std::string    error  = result.error;
    // the snapshot of the prototypes of the run is taken before the VM goes away: the record
    // never keeps a Proto* (coverage.h)
    vm.snapshot_coverage(path, result.protos);

    std::ostringstream out;
    if (result.ok) {
        rvm::coverage_report(format, *vm.coverage, vm, out, std::vector<std::string>{path}, {});
    }
    vm.shutdown();

    REQUIRE(error == "");
    if (!error.empty()) {
        INFO(name << ": " << error);
    }
    return trim_lines(out.str());
}

// the text report of one program (the format of the ticket)
std::string report_of(std::string const& name, std::size_t argc = 1) {
    return report_of(name, "text", argc);
}

// the report of the run is the expected file
std::string expected_of(std::string const& name) {
    return trim_lines(read_file(coverage_folder / (name + ".txt")));
}

// the expected file of a report of another format (`<name>.lcov`, `<name>.json`, ...)
std::string expected_file_of(std::string const& name, std::string const& format) {
    return trim_lines(read_file(coverage_folder / (name + "." + format)));
}

}  // namespace

TEST_CASE("RVM_coverage_if_else") {
    // one side of the `if` never ran: the branch is partial, on one side only. The body of a
    // function is recorded like the one of the module: both `return` lines ran here
    std::string const name = "if_else";
    REQUIRE(report_of(name, 2) == expected_of(name));
}

TEST_CASE("RVM_coverage_if_else_other_side") {
    // no argument: run_source puts the file in sys.argv, so `classify` runs with n == 1 and takes
    // the other side of the `if`: `return "positive"` is the missed line and the target
    std::string const name = "if_else";
    std::string const path = "tests/coverage/" + name + ".py";
    std::string const code = read_file(coverage_folder / (name + ".py"));
    rvm::VM vm;
    vm.coverage = std::make_shared<rvm::Coverage>();
    rvm::RunResult result = vm.run_source(code, path);
    vm.snapshot_coverage(path, result.protos);
    REQUIRE(result.ok);

    rvm::FileCoverage const* file = vm.coverage->find_file(path);
    REQUIRE(file != nullptr);
    for (int line: file->all_lines()) {
        INFO("line " << line);
        REQUIRE(file->line_ran(line) == (line != 9));
    }
    REQUIRE(file->partial_count() == 1u);
    REQUIRE(file->missing_branches() == std::vector<std::string>{"line 8: never jumped to 9"});
    vm.shutdown();
}

TEST_CASE("RVM_coverage_exit_target") {
    // the side that leaves the function is `exit`, not the line of the implicit return
    std::string const path = "exit_target.py";
    rvm::VM           vm;
    vm.coverage           = std::make_shared<rvm::Coverage>();
    rvm::RunResult result = vm.run_source("def f(n):\n    if n > 0:\n        n = 2\nf(1)\n", path);
    vm.snapshot_coverage(path, result.protos);
    REQUIRE(result.ok);
    rvm::FileCoverage const* file = vm.coverage->find_file(path);
    REQUIRE(file != nullptr);
    REQUIRE(file->missing_branches() == std::vector<std::string>{"line 2: never jumped to exit"});
    vm.shutdown();
}

TEST_CASE("RVM_coverage_loop_never") {
    // the body of the loop never ran: its branch is partial too
    std::string const name = "loop_never";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_short_circuit") {
    // `flag and flag > 0`: the second operand is a branch of its own
    std::string const name = "short_circuit";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_branch_lines") {
    // a `while <compare>` and both kinds of `elif` are reported on the line of their test, as
    // coverage.py does (the expected file lists its missing_branches)
    std::string const name = "branch_lines";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_never_called") {
    // the lines of a function that never ran are missed
    std::string const name = "never_called";
    REQUIRE(report_of(name, 2) == expected_of(name));
}

TEST_CASE("RVM_coverage_folded") {
    // a branch the constant folding removed leaves no TEST in the compiled code: it is folded,
    // never missed
    std::string const name = "folded";
    REQUIRE(report_of(name, 2) == expected_of(name));
}

TEST_CASE("RVM_coverage_pragma") {
    // `# pragma: no cover` takes the block out of the report
    std::string const name = "pragma";
    REQUIRE(report_of(name, 2) == expected_of(name));
}

TEST_CASE("RVM_coverage_merge") {
    // two VMs sharing one coverage (the `lython tests` runner, the threads): the same file run
    // twice, the two recordings merged by (line, ordinal). The first VM has two arguments (the
    // body of the `if`), the second none (the other side): the merge ORs the sides
    std::string const name   = "branches_merge";
    std::string const path   = "tests/coverage/" + name + ".py";
    std::string const code   = read_file(coverage_folder / (name + ".py"));
    auto              coverage = std::make_shared<rvm::Coverage>();

    rvm::VM first;
    first.coverage = coverage;
    first.argv     = {name, "1"};
    rvm::RunResult a = first.run_source(code, path);
    first.snapshot_coverage(path, a.protos);
    first.shutdown();

    rvm::VM second;
    second.coverage  = coverage;
    rvm::RunResult b = second.run_source(code, path);
    second.snapshot_coverage(path, b.protos);
    REQUIRE(a.ok);
    REQUIRE(b.ok);

    std::ostringstream out;
    rvm::coverage_text(*coverage, second, out, std::vector<std::string>{path}, {});
    second.shutdown();
    REQUIRE(trim_lines(out.str()) == trim_lines(read_file(coverage_folder / (name + ".txt"))));

    // one record per branch (the `for` and the `if`), not one per VM, each with both sides
    rvm::FileCoverage const* file = coverage->find_file(path);
    REQUIRE(file != nullptr);
    REQUIRE(file->branches.size() == 2u);
    REQUIRE(file->branches[0].line == 10);
    REQUIRE(file->branches[0].loop);
    REQUIRE(file->branches[1].line == 12);
    REQUIRE_FALSE(file->branches[1].loop);
    for (std::size_t i = 0; i < 2; i++) {
        REQUIRE(file->sides_of(int(i)).jump);
        REQUIRE(file->sides_of(int(i)).fallthrough);
    }
    REQUIRE(file->partial_count() == 0u);
    REQUIRE(file->missed() == 0u);
}

TEST_CASE("RVM_coverage_concurrent") {
    // VMs on several threads write one coverage at once (threads.cpp shares the parent's): the
    // records are made, compiled into (record_coverage_source) and snapshotted concurrently, so
    // a lock that does not cover the write is a data race tsan reports (ctest label `threads`)
    auto                     coverage = std::make_shared<rvm::Coverage>();
    std::size_t const        nthreads = 4, runs = 8;
    std::vector<std::thread> threads;
    std::atomic<int>         ready{0};
    std::atomic<int>         failed{0};
    for (std::size_t t = 0; t < nthreads; t++) {
        threads.emplace_back([&, t]() {
            ready += 1;
            while (ready.load() < int(nthreads)) {
                std::this_thread::yield();
            }
            for (std::size_t k = 0; k < runs; k++) {
                // a new file per run (a new record), and one shared by every thread
                for (std::string const& path: {"t" + std::to_string(t) + "_" + std::to_string(k) + ".py",
                                               std::string("shared.py")}) {
                    rvm::VM vm;
                    vm.coverage          = coverage;
                    rvm::RunResult result = vm.run_source("x = 1\nif x > 0:\n    x = 2\n", path);
                    vm.snapshot_coverage(path, result.protos);
                    failed += result.ok ? 0 : 1;
                    vm.shutdown();
                }
            }
        });
    }
    for (std::thread& thread: threads) {
        thread.join();
    }
    REQUIRE(failed == 0);
    REQUIRE(coverage->files.size() == nthreads * runs + 1);
    for (rvm::FileCoverage const& file: coverage->files) {
        INFO(file.file);
        REQUIRE(file.lines_ran == std::vector<int>{1, 2, 3});
        REQUIRE(file.branches.size() == 1u);
    }
}

// ---------------------------------------------------------------------------
// the other reports: the same programs, each compared with its own expected file
// ---------------------------------------------------------------------------

// the programs of the text report, each in the three other formats. `folded` and `pragma` are
// the two whose records hold something the other reports show differently: a branch the folding
// removed (`-` in the LCOV, `folded_jump` in the JSON, `????? ` in the annotated source) and the
// lines a `# pragma: no cover` excludes (no `DA` line at all, `????? ` when annotated)
TEST_CASE("RVM_coverage_lcov") {
    for (std::string const& name: {"if_else", "loop_never", "short_circuit", "never_called",
                                   "folded", "pragma"}) {
        INFO(name);
        REQUIRE(report_of(name, "lcov", 2) == expected_file_of(name, "lcov"));
    }
}

TEST_CASE("RVM_coverage_json") {
    for (std::string const& name: {"if_else", "loop_never", "short_circuit", "never_called",
                                   "folded", "pragma"}) {
        INFO(name);
        REQUIRE(report_of(name, "json", 2) == expected_file_of(name, "json"));
    }
}

TEST_CASE("RVM_coverage_annotate") {
    for (std::string const& name: {"if_else", "loop_never", "short_circuit", "never_called",
                                   "folded", "pragma"}) {
        INFO(name);
        REQUIRE(report_of(name, "annotate", 2) == expected_file_of(name, "annotate"));
    }
}