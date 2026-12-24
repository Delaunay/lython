#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "revision_data.h"
#include "rvm/loop.h"
#include "rvm/vm.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

using namespace lython;

// Several VMs run at the same time on different threads: each VM owns its heap, collector,
// names and event loop, the compiler pipeline (lexer, parser, lowering, compiler) keeps no
// shared mutable state. Run under ThreadSanitizer to find the data races: a build with
// -fsanitize=thread in CMAKE_CXX_FLAGS / CMAKE_EXE_LINKER_FLAGS (and WITH_VALGRIND=ON: the
// system allocator), then `setarch $(uname -m) -R bin/rvm_threads_test` (tsan needs the
// address space layout randomization off on recent kernels)

namespace {

std::string read(std::filesystem::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

struct Program {
    std::string name;
    std::string path;
    std::string code;
    std::string expected;
};

struct Outcome {
    std::string program;
    bool        ok = false;
    std::string error;
    std::string output;
    std::string expected;
};

// the programs every thread compiles and runs (asyncio, generics, namespaces, imports from
// the disk, frozen modules)
std::vector<Program> load_programs() {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    std::vector<Program> programs;
    for (const char* name: {"basics",
                            "classes",
                            "generators",
                            "asyncio_module",
                            "coroutines",
                            "type_params",
                            "sys_module",
                            "exceptions",
                            "functools_module",
                            "collections_module",
                            "dataclasses_module",
                            "enum_module",
                            "imports",
                            "strings",
                            "containers"}) {
        Program p;
        p.name     = name;
        p.path     = (folder / (std::string(name) + ".py")).string();
        p.code     = read(folder / (std::string(name) + ".py"));
        p.expected = read(folder / (std::string(name) + ".out"));
        programs.push_back(p);
    }
    return programs;
}

Outcome run(Program const& program, std::size_t gc_stress, std::string const& loop_backend) {
    std::stringstream out;
    rvm::VM           vm;
    vm.out          = &out;
    vm.loop_backend = loop_backend;
    if (gc_stress > 0) {
        vm.set_gc_stress(gc_stress);
    }

    Outcome outcome;
    outcome.program      = program.name;
    rvm::RunResult result = vm.run_source(program.code, program.path);
    outcome.ok           = result.ok;
    outcome.error        = result.error;
    outcome.output       = out.str();
    outcome.expected     = program.expected;
    return outcome;
}

void run_concurrently(std::size_t nthreads, std::size_t gc_stress) {
    outlog().disable_all();
    std::vector<Program> programs = load_programs();

    std::vector<std::vector<Outcome>> outcomes(nthreads);
    std::vector<std::thread>          threads;
    std::atomic<int>                  ready{0};

    for (std::size_t t = 0; t < nthreads; t++) {
        threads.emplace_back([&, t]() {
            // start together to maximise the overlap
            ready += 1;
            while (ready.load() < int(nthreads)) {
                std::this_thread::yield();
            }
            // each thread starts at a different program, the threads use the event loop
            // backends in turn
            std::vector<std::string> backends = rvm::loop_backends();
            std::string const&       backend  = backends[t % backends.size()];
            for (std::size_t i = 0; i < programs.size(); i++) {
                outcomes[t].push_back(run(programs[(i + t) % programs.size()], gc_stress, backend));
            }
        });
    }
    for (std::thread& th: threads) {
        th.join();
    }

    for (std::size_t t = 0; t < nthreads; t++) {
        for (Outcome const& outcome: outcomes[t]) {
            INFO("thread " << t << ": " << outcome.program);
            INFO(outcome.error);
            REQUIRE(outcome.ok);
            REQUIRE(outcome.output == outcome.expected);
        }
    }
}

}  // namespace

TEST_CASE("RVM_concurrent_vms") { run_concurrently(4, 0); }

// the collector runs often in every VM at the same time
TEST_CASE("RVM_concurrent_vms_gc_stress") { run_concurrently(3, 200); }
