#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "libtest.h"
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
// -DLY_SANITIZE=thread (CI: the tsan job)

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
// the disk, frozen modules), in parts of about the same duration (a Catch2 section each,
// `-c part<i>`): one ctest per part keeps each well under the per-test timeout of CI
// (tests/CMakeLists.txt, rvm_threads.<case>.part0-4)
std::vector<std::vector<const char*>> const program_parts = {
    {"type_params"},
    {"asyncio_module", "basics", "classes"},
    {"collections_module", "coroutines", "generators"},
    {"enum_module", "dataclasses_module", "sys_module", "exceptions"},
    {"functools_module", "imports", "strings", "containers"},
};

std::vector<Program> load_programs(std::vector<const char*> const& names) {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";

    std::vector<Program> programs;
    for (const char* name: names) {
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

void run_concurrently(std::size_t                 nthreads,
                      std::size_t                 gc_stress,
                      std::vector<Program> const& programs) {
    outlog().disable_all();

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

void run_parts(std::size_t nthreads, std::size_t gc_stress) {
    // a part CMake does not know would not run (-c of an unknown section passes)
    REQUIRE(program_parts.size() == 5);
    for (std::size_t part = 0; part < program_parts.size(); part++) {
        SECTION("part" + std::to_string(part)) {
            require_section("part" + std::to_string(part));
            run_concurrently(nthreads, gc_stress, load_programs(program_parts[part]));
        }
    }
    require_a_section_ran();
}

}  // namespace

TEST_CASE("RVM_concurrent_vms", "[parts]") { run_parts(4, 0); }

// the collector runs often in every VM at the same time
TEST_CASE("RVM_concurrent_vms_gc_stress", "[parts]") { run_parts(3, 200); }

// =============================================================================
// The threads module (src/rvm/threads.cpp) and the portable values (src/rvm/portable.h)
// =============================================================================

#include "rvm/portable.h"

namespace {

std::string run_captured(rvm::VM& vm, std::string const& code, rvm::RunResult& result) {
    std::stringstream out;
    vm.out = &out;
    result = vm.run_source(code, "<string>");
    return out.str();
}

}  // namespace

// a value copied out of a VM is made again in another VM running on another thread
TEST_CASE("RVM_portable_values") {
    outlog().disable_all();
    rvm::Portable portable;
    {
        rvm::VM        vm;
        rvm::RunResult result = vm.run_source(
            "value = {'a': [1, 2.5, (3, None)], 2: {1, 2}, 'b': b'x', 'big': 10**30, 'c': 1j,\n"
            "         'f': frozenset({4}), 'e': ..., 't': (True, False), 'ba': bytearray(b'y')}\n");
        REQUIRE(result.ok);
        // the host looks up the tables of the VM outside of a call: the keys hash through
        // current_vm()
        rvm::VM* previous  = rvm::current_vm();
        rvm::current_vm()  = &vm;
        rvm::TValue* value = vm.modules->table.find(vm.str("__main__"))->as<rvm::Module>()->globals->table.find(
            vm.str("value"));
        rvm::current_vm() = previous;
        REQUIRE(value != nullptr);
        portable = rvm::to_portable(vm, *value);
    }
    std::string expected = "{'a': [1, 2.5, (3, None)], 2: {1, 2}, 'b': b'x', 'big': "
                           "1000000000000000000000000000000, 'c': 1j, 'f': frozenset({4}), 'e': Ellipsis, "
                           "'t': (True, False), 'ba': bytearray(b'y')}";
    REQUIRE(portable.repr() == expected);

    std::string repr;
    std::thread other([&]() {
        rvm::VM     vm;
        rvm::TValue value = rvm::from_portable(vm, portable);
        repr              = vm.repr(value);
    });
    other.join();
    REQUIRE(repr == expected);

    // what can not be copied
    rvm::VM vm;
    for (const char* code: {"object()", "lambda: 1", "memoryview(b'x')", "type"}) {
        rvm::RunResult result = vm.run_source(std::string("import threads\nthreads.Channel().send(") + code + ")\n");
        INFO(code);
        REQUIRE(!result.ok);
        REQUIRE(result.error.find("TypeError: cannot copy") != std::string::npos);
    }
}

// starting a thread needs the Threads capability
TEST_CASE("RVM_threads_capability") {
    outlog().disable_all();
    rvm::VM        vm(rvm::Capabilities::all().without(rvm::Capability::Threads));
    rvm::RunResult result;
    std::string    out = run_captured(vm,
                                   "import threads\n"
                                   "ch = threads.Channel()\n"
                                   "ch.send([1, 2])\n"
                                   "print(ch.recv())\n"
                                   "t = threads.Thread('main', source='def main(): return 1\\n')\n"
                                   "try:\n"
                                   "    t.start()\n"
                                   "except PermissionError as e:\n"
                                   "    print(e)\n",
                                   result);
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(out == "[1, 2]\nstarting a thread is not allowed: the VM has no 'threads' capability\n");
}

// a thread of a VM without the Output capability prints to buffers, written to the output of
// the VM that joins it
TEST_CASE("RVM_threads_captured_output") {
    outlog().disable_all();
    rvm::VM vm(rvm::Capabilities::comptime().with(rvm::Capability::Threads));
    rvm::RunResult result = vm.run_source("import threads\n"
                                          "src = 'def main(n):\\n    print(\"in thread\", n)\\n    return n * 2\\n'\n"
                                          "print('before')\n"
                                          "t = threads.Thread('main', args=(21,), source=src)\n"
                                          "print(t.start().join())\n",
                                          "<string>");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(vm.captured_stdout() == "before\nin thread 21\n42\n");
}

// a thread compiles its own code, so it takes the optimize level of the VM that started it
// (ThreadJob::optimize, VM::set_optimize): under -O its asserts are stripped and `__debug__` is
// false, exactly as in the parent
TEST_CASE("RVM_threads_optimize", "[threads]") {
    outlog().disable_all();
    std::string const source = "import threads\n"
                               "t = threads.Thread('main', source='''\n"
                               "import sys\n"
                               "def main():\n"
                               "    assert False, 'never'\n"
                               "    if __debug__:\n"
                               "        print('debug block')\n"
                               "    print('in thread', __debug__, sys.flags.optimize)\n"
                               "''')\n"
                               "print(t.start().join())\n";

    // without -O: the thread evaluates its failing assert and join() raises it in the parent
    // (the output the thread printed is dropped when the thread fails, the parent only writes it
    // back on a successful join)
    {
        rvm::VM vm(rvm::Capabilities::comptime().with(rvm::Capability::Threads));
        rvm::RunResult result = vm.run_source(source, "<string>");
        INFO(result.error);
        REQUIRE(!result.ok);
        REQUIRE(result.error.find("AssertionError: never") != std::string::npos);
        REQUIRE(vm.captured_stdout().empty());
    }

    // -O: the assert of the thread is gone, `__debug__` is false in it and the flags say the level
    {
        rvm::VM vm(rvm::Capabilities::comptime().with(rvm::Capability::Threads));
        vm.set_optimize(1);
        rvm::RunResult result = vm.run_source(source, "<string>");
        INFO(result.error);
        REQUIRE(result.ok);
        REQUIRE(vm.captured_stdout() == "in thread False 1\nNone\n");
    }
}

// many threads exchanging values through one channel while their VMs collect often
TEST_CASE("RVM_threads_channel_stress") {
    outlog().disable_all();
    rvm::VM vm;
    vm.set_gc_stress(100);
    rvm::RunResult result;
    std::string    out = run_captured(vm,
                                   "import threads\n"
                                   "src = '''\n"
                                   "def produce(ch, k, n):\n"
                                   "    for i in range(n):\n"
                                   "        ch.send((k, [i] * 3, {'i': str(i)}))\n"
                                   "    return k\n"
                                   "'''\n"
                                   "ch = threads.Channel(4)\n"
                                   "ts = [threads.Thread('produce', args=(ch, k, 200), source=src).start() for k in range(6)]\n"
                                   "seen = {}\n"
                                   "for _ in range(6 * 200):\n"
                                   "    k, items, d = ch.recv()\n"
                                   "    assert items == [items[0]] * 3 and d == {'i': str(items[0])}\n"
                                   "    seen[k] = seen.get(k, 0) + items[0]\n"
                                   "print(sorted(t.join() for t in ts), sorted(seen.items()))\n",
                                   result);
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(out == "[0, 1, 2, 3, 4, 5] [(0, 19900), (1, 19900), (2, 19900), (3, 19900), (4, 19900), (5, 19900)]\n");
}
