#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "rvm/limits.h"
#include "rvm/vm.h"

#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace lython;
using rvm::Capabilities;
using rvm::Capability;

// A sandbox is a VM made for a program the host does not trust (rvm/limits.h): the capabilities
// it grants, the hard limits of its run and the native modules it refuses. The names of the
// capabilities are the single list of rvm/capabilities.cpp, shared with the wasm bundle.

namespace {

struct Run {
    rvm::RunResult result;
    std::string    out;
    std::string    err;
};

Run run(rvm::VM& vm, std::string const& code) {
    Run r;
    r.result = vm.run_source(code);
    r.out    = vm.captured_stdout();
    r.err    = vm.captured_stderr();
    return r;
}

// the last line of the traceback of a failed run
std::string error_line(Run const& r) {
    std::string text = r.result.error;
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    return text.substr(text.rfind('\n') + 1);
}

// split a comma separated list, like the command line does (--allow=FileRead,Output)
std::vector<std::string> split(std::string const& text) {
    std::vector<std::string> items;
    if (text.empty()) {
        return items;
    }
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(',', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        items.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return items;
}

// the capabilities of a sandbox made from `allow` / `deny` ('all' is the whole set)
Capabilities caps_of(std::string const& allow, std::string const& deny = "") {
    rvm::Capabilities granted;
    for (std::string const& item: split(allow)) {
        granted = item == "all" ? Capabilities::all() : granted.with(rvm::parse_capability(item));
    }
    for (std::string const& item: split(deny)) {
        granted = item == "all" ? Capabilities::none() : granted.without(rvm::parse_capability(item));
    }
    return granted;
}

}  // namespace

// the names of the capabilities: one list, shared by the command line and the wasm bundle
TEST_CASE("RVM_sandbox_capability_names") {
    outlog().disable_all();
    std::vector<rvm::CapabilityName> const& names = rvm::capability_names();
    REQUIRE(names.size() == 11);

    // the names are the ones a host grants ('file_read', 'event_loop', ...) and the ones of the
    // command line ('FileRead', 'Output'): the case, the '_' and the '-' do not matter
    REQUIRE(rvm::parse_capability("FileRead") == Capability::FileRead);
    REQUIRE(rvm::parse_capability("file_read") == Capability::FileRead);
    REQUIRE(rvm::parse_capability("FILE-READ") == Capability::FileRead);
    REQUIRE(rvm::parse_capability("Output") == Capability::Output);
    REQUIRE(rvm::parse_capability("output") == Capability::Output);
    REQUIRE(rvm::parse_capability("EventLoop") == Capability::EventLoop);
    REQUIRE(rvm::parse_capability("event_loop") == Capability::EventLoop);

    // every capability of the list is named by it
    for (rvm::CapabilityName const& named: names) {
        REQUIRE(rvm::parse_capability(named.first) == named.second);
        REQUIRE(rvm::parse_capability(std::string(named.first)) == named.second);
    }

    // an unknown name is an error
    REQUIRE_THROWS_AS(rvm::parse_capability("Syscall"), std::invalid_argument);
    REQUIRE_THROWS_AS(rvm::parse_capability("FileReads"), std::invalid_argument);
    try {
        rvm::parse_capability("Syscall");
        FAIL("an unknown capability name must be rejected");
    } catch (std::invalid_argument const& error) {
        REQUIRE(std::string(error.what()) == "unknown capability: Syscall");
    }

    // the name used in the error messages of the VM
    REQUIRE(std::string(rvm::capability_name(Capability::FileRead)) == "file read");
    REQUIRE(std::string(rvm::capability_name(Capability::Network)) == "network");
}

// the names the wasm JS API prints back (ly.capabilities(), Session.capabilities()): the same
// capabilities as the list above, in snake_case, the spelling of the JS API
TEST_CASE("RVM_sandbox_capability_js_names") {
    outlog().disable_all();
    std::vector<rvm::CapabilityName> const& js = rvm::capability_js_names();
    std::vector<rvm::CapabilityName> const& names = rvm::capability_names();
    REQUIRE(js.size() == names.size());
    REQUIRE(js.size() == 11);

    // the same capabilities, in the same order, under a name parse_capability resolves
    for (std::size_t i = 0; i < js.size(); ++i) {
        REQUIRE(js[i].second == names[i].second);
        REQUIRE(rvm::parse_capability(js[i].first) == js[i].second);
        REQUIRE(rvm::parse_capability(names[i].first) == js[i].second);
    }

    // the names the JS API and its tests use
    std::vector<std::string> const spelled = {
        "file_read", "output", "clock", "random", "event_loop", "environment", "exit", "threads",
        "file_write", "input", "network",
    };
    for (std::size_t i = 0; i < spelled.size(); ++i) {
        REQUIRE(std::string(js[i].first) == spelled[i]);
    }
}

// --allow=FileRead,Output grants exactly those
TEST_CASE("RVM_sandbox_allow") {
    outlog().disable_all();
    Capabilities granted = caps_of("FileRead,Output");
    REQUIRE(granted.has(Capability::FileRead));
    REQUIRE(granted.has(Capability::Output));
    REQUIRE(!granted.has(Capability::Clock));
    REQUIRE(!granted.has(Capability::FileWrite));
    REQUIRE(!granted.has(Capability::Threads));

    // the VM of the sandbox: the granted capabilities, the rest raises a PermissionError
    rvm::SandboxOptions options;
    options.caps = granted;
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::VM&                 vm   = *made;
    Run                      r    = run(vm, "import sys\nprint('hello')\nprint('oops', file=sys.stderr)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out.empty());
    REQUIRE(r.err.empty());

    // a sandbox without Output writes to the buffers of the VM, one with it to its streams
    std::stringstream out;
    rvm::VM           with_output(granted.with(Capability::Output));
    with_output.out = &out;
    REQUIRE(with_output.run_source("print(1)\n").ok);
    REQUIRE(out.str() == "1\n");

    // the clock is not granted: `import time` is refused by its capability
    rvm::VM no_clock(granted);
    r      = run(no_clock, "import time\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ImportError: import of '_time' is not allowed: the VM has no 'clock' capability");

    // 'all' grants every capability, a name refused by --deny is not granted
    REQUIRE(caps_of("all").bits == Capabilities::all().bits);
    REQUIRE(!caps_of("all", "Output").has(Capability::Output));
    REQUIRE(caps_of("Output", "Output").bits == 0);
}

// --deny=Output captures: the program writes to the buffers of the VM
TEST_CASE("RVM_sandbox_deny") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps = Capabilities::all().without(Capability::Output);
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::VM&                 vm   = *made;

    Run r = run(vm, "import sys\nprint('hello')\nprint('oops', file=sys.stderr)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    // the output goes to the buffers of the VM (run() copies them), not to the streams of the
    // process: nothing is written to stdout / stderr
    REQUIRE(r.out == "hello\n");
    REQUIRE(r.err == "oops\n");

    // the capability is refused, not the module: `_os` is still there (the sandbox denies it
    // only by default), only its write fails
    rvm::SandboxOptions       kept;
    kept.caps                 = options.caps;
    kept.deny_modules         = {"threads"};
    std::unique_ptr<rvm::VM>  noisy = rvm::VM::sandbox(kept);
    r = run(*noisy, "import _os\ntry:\n    _os.write(1, b'x')\nexcept OSError as e:\n    print(type(e).__name__)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "PermissionError\n");

    // 'all' denied: nothing is granted
    rvm::SandboxOptions none;
    none.caps = Capabilities::none();
    std::unique_ptr<rvm::VM> quiet = rvm::VM::sandbox(none);
    r = run(*quiet, "print('captured')\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "captured\n");
}

// --sandbox refuses the modules that touch the OS and captures the output
TEST_CASE("RVM_sandbox_default_deny") {
    outlog().disable_all();
    rvm::SandboxOptions options;  // no capability, the default denied modules
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::VM&                 vm   = *made;

    // print() goes to the buffer of the VM, the disk is out of reach
    Run r = run(vm, "print('hello')\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "hello\n");
    REQUIRE(vm.captured_stdout() == "hello\n");

    // the disk is out of reach: open() raises a PermissionError (io needs _os, which the
    // sandbox refuses: the program cannot even import io)
    r = run(vm, "open('/etc/passwd')\n");
    INFO(r.result.error);
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ModuleNotFoundError: No module named '_os'");

    // a sandbox that keeps `_os` reaches the capability gate of the file system
    rvm::SandboxOptions       with_os;
    with_os.deny_modules      = {"threads"};
    std::unique_ptr<rvm::VM>  openable = rvm::VM::sandbox(with_os);
    r = run(*openable, "open('/etc/passwd')\n");
    INFO(r.result.error);
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r).rfind("PermissionError: opening a file for reading is not allowed", 0) == 0);

    // the natives that touch the OS are refused: `import` finds no module
    for (std::string const& name: {"_os", "threads"}) {
        r = run(vm, "import " + name + "\n");
        REQUIRE(!r.result.ok);
        REQUIRE(error_line(r) == "ModuleNotFoundError: No module named '" + name + "'");
    }
    // the module is refused for the program too, and the rest of the natives still work
    r = run(vm,
            "import math\n"
            "print(math.factorial(5))\n"
            "for name in ['_os', 'threads']:\n"
            "    try:\n"
            "        __import__(name)\n"
            "    except ModuleNotFoundError as e:\n"
            "        print(e)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == "hello\n120\nNo module named '_os'\nNo module named 'threads'\n");

    // a sandbox may refuse another module: `import gc` is then a ModuleNotFoundError
    rvm::SandboxOptions gc_denied;
    gc_denied.deny_modules = {"gc"};
    std::unique_ptr<rvm::VM> without_gc = rvm::VM::sandbox(gc_denied);
    r = run(*without_gc, "import gc\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ModuleNotFoundError: No module named 'gc'");
}

// the default denial: a sandbox that refuses nothing refuses `_os` and `threads`
TEST_CASE("RVM_sandbox_default_modules") {
    outlog().disable_all();
    rvm::SandboxOptions      options;
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    Run                      r    = run(*made, "import threads\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ModuleNotFoundError: No module named 'threads'");

    // `os` of the library imports `_os`: the same refusal, through the library
    r = run(*made, "import os\n");
    REQUIRE(!r.result.ok);
    REQUIRE(error_line(r) == "ModuleNotFoundError: No module named '_os'");
}

// the reason of the run (RunResult::reason): finished, exit, exception
TEST_CASE("RVM_sandbox_stop_reason") {
    outlog().disable_all();
    rvm::VM vm;

    rvm::RunResult result = vm.run_source("print('done')\n");
    REQUIRE(result.ok);
    REQUIRE(result.reason == rvm::StopReason::Finished);
    REQUIRE(std::string(rvm::stop_reason_name(result.reason)) == "finished");

    result = vm.run_source("import sys\nsys.exit(3)\n");
    REQUIRE(!result.ok);
    REQUIRE(result.exited);
    REQUIRE(result.exit_code == 3);
    REQUIRE(result.reason == rvm::StopReason::Exit);
    REQUIRE(std::string(rvm::stop_reason_name(result.reason)) == "exit");

    result = vm.run_source("raise ValueError('boom')\n");
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Exception);
    REQUIRE(std::string(rvm::stop_reason_name(result.reason)) == "exception");

    // a source that does not compile: the run stopped on an exception
    result = vm.run_source("def f(:\n");
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Exception);

    // the names of the reasons
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Budget)) == "budget");
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Memory)) == "memory");
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Time)) == "time");
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Output)) == "output");
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Depth)) == "depth");
    REQUIRE(std::string(rvm::stop_reason_name(rvm::StopReason::Internal)) == "internal");
}

// how much the program wrote (RunResult::output_bytes): print(), sys.stdout / sys.stderr
TEST_CASE("RVM_sandbox_output_bytes") {
    outlog().disable_all();
    rvm::VM vm(Capabilities::all());

    rvm::RunResult result = vm.run_source("print('hello')\n");
    REQUIRE(result.ok);
    REQUIRE(result.output_bytes == 6);  // 'hello\n'

    result = vm.run_source("import sys\nprint('a', file=sys.stderr)\nsys.stdout.write('xy')\n");
    REQUIRE(result.ok);
    REQUIRE(result.output_bytes == 2);  // 'a\n' (print to sys.stderr); the write() of a stream
                                        // is counted by part 2 (the output limit)

    // a run that wrote nothing counts nothing, and the runs of one VM add up
    result = vm.run_source("x = 1\n");
    REQUIRE(result.ok);
    REQUIRE(result.output_bytes == 0);

    rvm::RunResult first = vm.run_source("print('one')\n");
    rvm::RunResult second = vm.run_source("print('two')\n");
    REQUIRE(first.output_bytes == 4);
    REQUIRE(second.output_bytes == 4);

    // the output of a sandbox without the Output capability is counted too (it goes to the
    // buffers of the VM)
    rvm::SandboxOptions      options;
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    result = made->run_source("print('captured')\n");
    REQUIRE(result.ok);
    REQUIRE(result.output_bytes == 9);  // 'captured\n'
}

// the limits a sandbox applies today (the step budget, the largest object, the recursion depth)
TEST_CASE("RVM_sandbox_limits") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps            = Capabilities::comptime();
    options.limits.steps    = 100;
    options.limits.max_depth = 5;
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::VM&                 vm   = *made;

    REQUIRE(vm.step_limited);
    REQUIRE(vm.step_budget == 100);
    REQUIRE(vm.max_depth == 5);

    // the budget runs out: the compile time VM raises its catchable RuntimeError, the guest
    // cannot hide that a limit was hit (limits_hit counts it)
    rvm::RunResult result = vm.run_source("while True:\n    pass\n");
    REQUIRE(!result.ok);
    REQUIRE(vm.limits_hit > 0);

    // the depth is the one of the sandbox: the recursion stops at 5 frames. The budget of the
    // case above is spent, so the depth is checked by a VM of its own
    rvm::SandboxOptions       shallow;
    shallow.caps              = Capabilities::comptime();
    shallow.limits.max_depth  = 5;
    std::unique_ptr<rvm::VM>  small = rvm::VM::sandbox(shallow);
    rvm::RunResult            depth = small->run_source("try:\n    def f(n):\n        return f(n + 1)\n    f(0)\nexcept RecursionError:\n    print('deep')\n");
    INFO(depth.error);
    REQUIRE(depth.ok);
    REQUIRE(depth.error.empty());

    // a native that runs long is interrupted too: str.count on a large string is quadratic, the
    // sandbox stops it in the middle of the native (a VM without a step budget runs it whole)
    rvm::SandboxOptions       bounded;
    bounded.caps              = Capabilities::comptime();
    bounded.limits.steps      = 1000;
    bounded.limits.max_object_size = 1 << 20;
    std::unique_ptr<rvm::VM>  slow = rvm::VM::sandbox(bounded);
    rvm::RunResult            native = slow->run_source("x = ('a' * 1000000).count('a')\nprint('done')\n");
    INFO(native.error);
    REQUIRE(!native.ok);
    REQUIRE(slow->limits_hit > 0);
    // the native charge comes off the same budget the interpreter counts: a native called again
    // and again spends it once, it does not get an allowance of `steps` between two safe points
    rvm::SandboxOptions       repeated;
    repeated.caps             = Capabilities::comptime();
    repeated.limits.steps     = 100000;
    repeated.limits.max_object_size = 1 << 20;
    std::unique_ptr<rvm::VM>  many = rvm::VM::sandbox(repeated);
    rvm::RunResult            over = many->run_source("s = 'a' * 90000\n"
                                                      "n = 0\n"
                                                      "for i in range(30000):\n"
                                                      "    n += s.count('a')\n"
                                                      "print(n)\n");
    INFO(over.error);
    REQUIRE(!over.ok);
    REQUIRE(many->limits_hit > 0);

    rvm::SandboxOptions       free_running;
    free_running.caps                 = Capabilities::comptime();
    free_running.limits.max_object_size = 1 << 20;
    std::unique_ptr<rvm::VM>  whole = rvm::VM::sandbox(free_running);
    rvm::RunResult            same  = whole->run_source("x = ('a' * 1000000).count('a')\nprint('done')\n");
    INFO(same.error);
    REQUIRE(same.ok);
    REQUIRE(whole->limits_hit == 0);
}
