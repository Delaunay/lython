#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "revision_data.h"
#include "rvm/coverage.h"
#include "rvm/vm.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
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
// The reports show the path the program ran under, which depends on the checkout: the expected
// files hold it relative to the source tree, the report is compared with that path replaced.

namespace {

std::filesystem::path const coverage_folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "coverage";

std::string read_file(std::filesystem::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// the path of the program relative to the source tree. The report shows the path the run used:
// a tool that wants it relative has the checkout to do it, so the test does it here, and the
// replacement is built by hand (a report names the file twice: the summary and the branches that
// never ran)
std::string shown(std::string report, std::string const& path) {
    std::string const root = std::string(_SOURCE_DIRECTORY) + "/";
    std::string const here = path.rfind(root, 0) == 0 ? path.substr(root.size()) : path;
    std::string       out;
    std::size_t       start = 0;
    for (;;) {
        auto const at = report.find(path, start);
        if (at == std::string::npos) {
            out += report.substr(start);
            return out;
        }
        out += report.substr(start, at - start);
        out += here;
        start = at + path.size();
    }
}

// the text report of one program: one VM, its own coverage, the report of that run only
std::string report_of(std::string const& name) {
    std::string const path = (coverage_folder / (name + ".py")).string();
    std::string const code = read_file(coverage_folder / (name + ".py"));
    REQUIRE(code.empty() == false);

    rvm::VM vm;
    vm.coverage = std::make_shared<rvm::Coverage>();
    vm.argv.push_back(name);
    rvm::RunResult result = vm.run_source(code, path);
    std::string    error  = result.error;
    // the prototypes the run made are read into the record before the VM goes away
    vm.collect_coverage(path, result.protos);

    std::ostringstream out;
    if (result.ok) {
        rvm::coverage_text(*vm.coverage, vm, out, std::vector<std::string>{path}, {});
    }
    vm.shutdown();

    REQUIRE(error == "");
    if (!error.empty()) {
        INFO(name << ": " << error);
    }
    return shown(out.str(), path);
}

// the report of the run is the expected file
std::string expected_of(std::string const& name) { return read_file(coverage_folder / (name + ".txt")); }

}  // namespace

TEST_CASE("RVM_coverage_if_else") {
    // one side of the `if` never ran: the branch is partial
    std::string const name = "if_else";
    REQUIRE(report_of(name) == expected_of(name));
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

TEST_CASE("RVM_coverage_never_called") {
    // the lines of a function that never ran are missed
    std::string const name = "never_called";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_folded") {
    // a branch the constant folding removed leaves no TEST in the compiled code: it is folded,
    // never missed
    std::string const name = "folded";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_pragma") {
    // `# pragma: no cover` takes the block out of the report
    std::string const name = "pragma";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_threads_merge") {
    // a thread runs in its own VM (src/rvm/threads.cpp): the report holds the lines of both VMs,
    // the merge is by source line (the thread recompiles the main module)
    std::string const name = "threads_merge";
    REQUIRE(report_of(name) == expected_of(name));
}

TEST_CASE("RVM_coverage_merge") {
    // two VMs sharing one coverage (the `lython tests` runner, the threads): the lines of both
    // are in the report, by source line
    std::string const name = "branches_merge";
    std::string const path = (coverage_folder / (name + ".py")).string();
    std::string const code = read_file(coverage_folder / (name + ".py"));

    auto coverage = std::make_shared<rvm::Coverage>();

    rvm::VM first;
    first.coverage = coverage;
    rvm::RunResult a = first.run_source(code, path);
    first.collect_coverage(path, a.protos);
    first.shutdown();

    // the second VM runs the same file: its prototypes are other objects, its pcs are the same
    // ones, and its record is merged by line
    rvm::VM second;
    second.coverage = coverage;
    rvm::RunResult b = second.run_source(code, path);
    second.collect_coverage(path, b.protos);
    second.shutdown();

    std::ostringstream out;
    REQUIRE(a.ok);
    REQUIRE(b.ok);
    rvm::coverage_text(*coverage, second, out, std::vector<std::string>{path}, {});
    REQUIRE(shown(out.str(), path) == expected_of(name));
}