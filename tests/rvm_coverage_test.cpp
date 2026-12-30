#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "revision_data.h"
#include "rvm/coverage.h"
#include "rvm/vm.h"

#include <filesystem>
#include <fstream>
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

// the text report of one program: one VM, its own coverage, the report of that run only
std::string report_of(std::string const& name) {
    // the path the program runs under: the one the expected report holds, relative to the source
    // tree (the report shows the path of the run, and a ctest runs from the build directory)
    std::string const path    = "tests/coverage/" + name + ".py";
    std::string const source  = (coverage_folder / (name + ".py")).string();
    std::string const code    = read_file(source);
    REQUIRE(code.empty() == false);
    rvm::VM vm;
    vm.coverage = std::make_shared<rvm::Coverage>();
    vm.argv.push_back(name);
    rvm::RunResult result = vm.run_source(code, path);
    std::string    error  = result.error;
    // the snapshot of the prototypes of the run is taken before the VM goes away: the record
    // never keeps a Proto* (coverage.h)
    vm.snapshot_coverage(path, result.protos);

    std::ostringstream out;
    if (result.ok) {
        rvm::coverage_text(*vm.coverage, vm, out, std::vector<std::string>{path}, {});
    }
    vm.shutdown();

    REQUIRE(error == "");
    if (!error.empty()) {
        INFO(name << ": " << error);
    }
    return out.str();
}

// the report of the run is the expected file
std::string expected_of(std::string const& name) { return read_file(coverage_folder / (name + ".txt")); }

}  // namespace

TEST_CASE("RVM_coverage_if_else") {
    // one side of the `if` never ran: the branch is partial. The body of a function is recorded
    // like the one of the module: both `return` lines ran here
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

TEST_CASE("RVM_coverage_merge") {
    // two VMs sharing one coverage (the `lython tests` runner, the threads): the lines of both
    // are in the report, merged by (line, ordinal). The second VM runs the same file: its
    // prototypes are other objects, its pcs are the same ones, and its record is merged
    std::string const name = "branches_merge";
    std::string const path   = "tests/coverage/" + name + ".py";
    std::string const source = (coverage_folder / (name + ".py")).string();
    std::string const code   = read_file(source);

    auto coverage = std::make_shared<rvm::Coverage>();

    rvm::VM first;
    first.coverage = coverage;
    rvm::RunResult a = first.run_source(code, path);
    first.snapshot_coverage(path, a.protos);
    first.shutdown();

    rvm::VM second;
    second.coverage = coverage;
    rvm::RunResult b = second.run_source(code, path);
    second.snapshot_coverage(path, b.protos);
    second.shutdown();

    std::ostringstream out;
    REQUIRE(a.ok);
    REQUIRE(b.ok);
    rvm::coverage_text(*coverage, second, out, std::vector<std::string>{path}, {});
    REQUIRE(out.str() == expected_of(name));
}