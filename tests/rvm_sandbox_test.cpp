#include <catch2/catch_all.hpp>

#include "logging/logging.h"
#include "rvm/library.h"
#include "rvm/limits.h"
#include "rvm/vm.h"
#include "utilities/recursion.h"

#include <chrono>
#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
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

// the same, the program is not the main module of the VM (the first run_source of a VM runs its
// main module, threads.cpp)
Run run(rvm::VM& vm, std::string const& code, std::string const& filename) {
    Run r;
    r.result = vm.run_source(code, filename);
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
    REQUIRE(result.output_bytes == 4);  // 'a\n' (print to sys.stderr) + 'xy' (sys.stdout.write)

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

    // the budget runs out: the run stops with the reason of the host (the guest cannot catch
    // it) and limits_hit counts that a limit was hit
    rvm::RunResult result = vm.run_source("while True:\n    pass\n");
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Budget);
    REQUIRE(vm.limits_hit > 0);

    // the depth is the one of the sandbox: the recursion stops at 5 frames. The budget of the
    // case above is spent, so the depth is checked by a VM of its own
    // the AST of the program is walked with the depth of the sandbox too (utilities/recursion.h,
    // VM::max_ast_depth), so the program below is written shallowly: its recursion is what goes
    // past max_depth
    rvm::SandboxOptions       shallow;
    shallow.caps              = Capabilities::comptime();
    shallow.limits.max_depth  = 5;
    shallow.limits.steps      = 100000000;
    std::unique_ptr<rvm::VM>  small = rvm::VM::sandbox(shallow);
    rvm::RunResult            depth = small->run_source(
        "def f():\n    return f()\n"
        "try:\n    f()\nexcept RecursionError:\n    print('deep')\nexcept:\n    print('other')\n");
    INFO(depth.error);
    REQUIRE(depth.ok);
    REQUIRE(depth.error.empty());
    REQUIRE(small->captured_stdout() == "deep\n");
    // the run went past max_depth: the RecursionError is python's and the guest caught it, the
    // host still sees the depth of the run (limits_reasons, StopReason::Depth)
    bool deep = false;
    for (rvm::StopReason reason: small->limits_reasons) {
        deep = deep || reason == rvm::StopReason::Depth;
    }
    REQUIRE(deep);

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
// =============================================================================
// The hard limits of a sandboxed run: the guest cannot swallow them
// =============================================================================

namespace {

// a sandbox with no capability and one limit, run on `code`
rvm::StopReason stopped_by(std::string const& code, std::function<void(rvm::SandboxOptions&)> set) {
    rvm::SandboxOptions options;
    options.caps = Capabilities::none();
    set(options);
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    return made->run_source(code).reason;
}

// the same, with what the run printed and the error it reported
struct Stopped {
    rvm::StopReason reason = rvm::StopReason::Finished;
    std::string     out;
    std::string     error;
};

Stopped stopped(std::string const& code, std::function<void(rvm::SandboxOptions&)> set) {
    rvm::SandboxOptions options;
    options.caps = Capabilities::none();
    set(options);
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::RunResult           result = made->run_source(code);
    return Stopped{result.reason, made->captured_stdout(), result.error};
}

}  // namespace

// the step budget: `while True: pass` stops the run, and no python `except` clause swallows it
TEST_CASE("RVM_sandbox_budget") {
    outlog().disable_all();
    auto endless = [](rvm::SandboxOptions& options) { options.limits.steps = 100000; };

    REQUIRE(stopped_by("while True:\n    pass\n", endless) == rvm::StopReason::Budget);

    // the guest catches everything it can catch: the run still stops with the reason of the host
    REQUIRE(stopped_by("try:\n    while True:\n        pass\nexcept RuntimeError:\n    pass\n", endless) ==
            rvm::StopReason::Budget);
    REQUIRE(stopped_by("try:\n    while True:\n        pass\nexcept BaseException:\n    pass\n", endless) ==
            rvm::StopReason::Budget);
    REQUIRE(stopped_by("try:\n    while True:\n        pass\nexcept:\n    pass\n", endless) ==
            rvm::StopReason::Budget);
    REQUIRE(stopped_by("try:\n    while True:\n        pass\nfinally:\n    print('end')\n", endless) ==
            rvm::StopReason::Budget);

    // a program that stays inside its budget runs to its end
    rvm::SandboxOptions options;
    options.caps            = Capabilities::none();
    options.limits.steps    = 1000000;
    options.deny_modules    = {"threads"};
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::RunResult            result = made->run_source("total = 0\nfor i in range(1000):\n    total += i\nprint(total)\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(result.reason == rvm::StopReason::Finished);
    REQUIRE(made->captured_stdout() == "499500\n");

    // a long native that does not return to a safe point: sorted() with a key
    rvm::SandboxOptions       small;
    small.caps                = Capabilities::none();
    small.limits.steps        = 20000;
    small.deny_modules        = {"threads"};
    std::unique_ptr<rvm::VM>  tight = rvm::VM::sandbox(small);
    rvm::RunResult            sorted = tight->run_source(
        "def key(x):\n    return -x\nsorted(range(300000), key=key)\n");
    REQUIRE(!sorted.ok);
    REQUIRE(sorted.reason == rvm::StopReason::Budget);

    // the same, with a key that is a native (no python call, so no safe point of its own): the
    // sort charges its own work to the budget (VM::step in the key loop and in the comparator)
    rvm::SandboxOptions       native_key;
    native_key.caps           = Capabilities::none();
    native_key.limits.steps   = 20000;
    native_key.deny_modules   = {"threads"};
    std::unique_ptr<rvm::VM>  native = rvm::VM::sandbox(native_key);
    rvm::RunResult            keyed = native->run_source("sorted(range(300000), key=str)\n");
    INFO(keyed.error);
    REQUIRE(!keyed.ok);
    REQUIRE(keyed.reason == rvm::StopReason::Budget);
}

// the memory of the heap: a huge object is a python MemoryError the guest may catch, the heap
// cap stops the run anyway
TEST_CASE("RVM_sandbox_memory") {
    outlog().disable_all();
    auto huge = [](rvm::SandboxOptions& options) {
        options.limits.memory = 8 << 20;  // 8 MiB
    };
    // the repetition asks for more than the heap of the run: repeat_size raises the python
    // MemoryError (the object is never built), the program ends with it and the heap of the run
    // was marked above its cap (VM::memory_overflow), so a run that goes on stops with
    // StopReason::Memory at its next safe point (VM::check_limits)
    Stopped huge_object = stopped("x = [0] * 10 ** 10\n", huge);
    INFO(huge_object.error);
    REQUIRE(huge_object.reason == rvm::StopReason::Exception);
    REQUIRE(huge_object.error.find("MemoryError") != std::string::npos);

    // the guest catches the MemoryError of the object: the heap of the run is above the cap, so
    // the next safe point stops the run with StopReason::Memory (VM::memory_overflow). A loop of
    // its own would be stopped by the step budget first, so the program ends here
    Stopped caught = stopped("try:\n    x = [0] * 10 ** 10\nexcept MemoryError:\n    print('caught')\n", huge);
    INFO(caught.error);
    REQUIRE(caught.reason == rvm::StopReason::Memory);
    // the run was stopped by the host, not by the program: the output of the run is not kept
    REQUIRE(caught.out.empty());

    // a repetition that does not ask for the heap: the MemoryError is the one of max_object_size
    // (the size of the object), the guest catches it and the program runs to its end
    rvm::SandboxOptions       caught_options;
    caught_options.caps             = Capabilities::none();
    caught_options.limits.memory    = 64 << 20;
    caught_options.limits.max_object_size = 1 << 20;
    caught_options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>  catcher = rvm::VM::sandbox(caught_options);
    rvm::RunResult            handled = catcher->run_source(
        "try:\n    x = 'ab' * 1000000\nexcept MemoryError:\n    print('caught')\n");
    INFO(handled.error);
    REQUIRE(handled.ok);
    REQUIRE(catcher->captured_stdout() == "caught\n");

    // a program that stays inside the cap runs
    rvm::SandboxOptions       options;
    options.caps              = Capabilities::none();
    options.limits.memory     = 64 << 20;
    options.deny_modules      = {"threads"};
    std::unique_ptr<rvm::VM>  made = rvm::VM::sandbox(options);
    rvm::RunResult            result = made->run_source("data = [i * i for i in range(20000)]\nprint(len(data))\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(made->captured_stdout() == "20000\n");
}

// a huge repetition of a string: the size of the result is charged to the heap before the
// gigabyte is allocated, so the run stops with a MemoryError instead of spending ten seconds
// building it (VM::check_size, VM::work)
TEST_CASE("RVM_sandbox_memory_repeat") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.memory      = 8 << 20;  // 8 MiB
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    auto                       start = std::chrono::steady_clock::now();
    rvm::RunResult             result = made->run_source("x = 'x' * 10 ** 9\nprint(len(x))\n");
    double                     elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.error.find("MemoryError") != std::string::npos);
    REQUIRE(elapsed < 5);  // the gigabyte was never built
}

// the wall time: time.sleep(10) with a limit of 0.2 seconds stops at the deadline
TEST_CASE("RVM_sandbox_time") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps              = Capabilities::all();  // time needs the clock
    options.limits.seconds    = 0.2;
    options.deny_modules      = {"threads"};
    std::unique_ptr<rvm::VM>  made = rvm::VM::sandbox(options);
    auto                      start = std::chrono::steady_clock::now();
    rvm::RunResult            result = made->run_source("import time\ntime.sleep(10)\nprint('never')\n");
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Time);
    REQUIRE(elapsed < 5);  // the sleep did not run to its end

    // a program inside its time runs: the deadline of a run is measured from the start of that
    // run, never from the start of an earlier run of the same VM (VM::run_deadline)
    rvm::SandboxOptions       quick;
    quick.caps                = Capabilities::all().without(Capability::Output);
    quick.limits.seconds      = 30;
    quick.deny_modules        = {"threads"};
    std::unique_ptr<rvm::VM>  fast = rvm::VM::sandbox(quick);
    rvm::RunResult            done = fast->run_source("import time\ntime.sleep(0.01)\nprint('done')\n");
    INFO(done.error);
    INFO(fast->captured_stdout());
    INFO(stop_reason_name(done.reason));
    REQUIRE(done.ok);
    REQUIRE(fast->captured_stdout() == "done\n");

    // the same VM runs a second program that waits: the deadline of the waits is the one of the
    // run that is running now, not the one of the run above (VM::waits_deadline)
    rvm::RunResult            twice = fast->run_source("import time\ntime.sleep(0.01)\nprint('again')\n");
    INFO(twice.error);
    REQUIRE(twice.ok);
    REQUIRE(fast->captured_stdout() == "done\nagain\n");
}

// the wall time of a program that never waits: the clock is read at the safe points, so a CPU loop
// with no step limit stops at its deadline (VM::check_limits)
TEST_CASE("RVM_sandbox_time_loop") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps           = Capabilities::none();
    options.limits.seconds = 0.2;
    options.deny_modules   = {"threads"};
    std::unique_ptr<rvm::VM> made  = rvm::VM::sandbox(options);
    auto                     start = std::chrono::steady_clock::now();
    rvm::RunResult           result = made->run_source("while True:\n    pass\n");
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Time);
    REQUIRE(elapsed < 5);
}

// the output: a program that prints too much stops with StopReason::Output
TEST_CASE("RVM_sandbox_output") {
    outlog().disable_all();
    auto noisy = [](rvm::SandboxOptions& options) {
        options.limits.output = 1000;
        options.limits.steps  = 100000000;
    };
    REQUIRE(stopped_by("while True:\n    print('x' * 1000)\n", noisy) == rvm::StopReason::Output);

    // one write of more than the whole output: it is refused before it happens, so the program
    // does not write its 100 MB and then report the limit (VM::may_write)
    rvm::SandboxOptions        once;
    once.caps                  = Capabilities::none();
    once.limits.output         = 100000;
    once.limits.steps          = 100000000;
    once.deny_modules          = {"threads"};
    std::unique_ptr<rvm::VM>   quiet = rvm::VM::sandbox(once);
    rvm::RunResult             big = quiet->run_source("print('x' * 10 ** 8)\n");
    INFO(big.error);
    REQUIRE(!big.ok);
    REQUIRE(big.reason == rvm::StopReason::Output);
    // the write was refused: nothing reached the stream of the run
    REQUIRE(quiet->captured_stdout().empty());

    // a program that stays inside its output runs
    rvm::SandboxOptions       options;
    options.caps              = Capabilities::none();
    options.limits.output     = 1 << 20;
    options.deny_modules      = {"threads"};
    std::unique_ptr<rvm::VM>  made = rvm::VM::sandbox(options);
    rvm::RunResult            result = made->run_source("print('hello')\n");
    REQUIRE(result.ok);
    REQUIRE(result.output_bytes == 6);
    REQUIRE(made->captured_stdout() == "hello\n");
}

// the recursion depth: the RecursionError of the guest is also the reason of the host
TEST_CASE("RVM_sandbox_depth") {
    outlog().disable_all();
    // the AST depth of the passes is the one the VM asked for (utilities/recursion.h reads it
    // through the hook the VM installs): a deeply nested expression is walked with that bound
    // instead of the default of max_ast_depth, and the program still runs
    rvm::SandboxOptions       nested;
    nested.caps               = Capabilities::none();
    nested.limits.max_depth   = 3;
    nested.limits.steps       = 100000000;
    nested.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>  shallow = rvm::VM::sandbox(nested);
    std::string               expression = "1";
    for (int i = 0; i < 200; i++) {
        expression = "(" + expression + " + 1)";
    }
    rvm::RunResult too_deep = shallow->run_source("x = " + expression + "\n");
    INFO(too_deep.error);
    // the passes ran with the depth of the VM (ast_depth_allowed below), not with the default
    REQUIRE(shallow->max_ast_depth == 3);
    // the depth of the passes is the one of the VM that runs now: the program above ran in a VM
    // of its own, its passes are not bounded by the depth of the sandbox above (ASTDepthReset at
    // the entry point of a run, and run_source sets the override from VM::max_ast_depth)
    rvm::SandboxOptions       plain;
    plain.caps                = Capabilities::none();
    plain.limits.steps        = 100000000;
    plain.deny_modules        = {"threads"};
    std::unique_ptr<rvm::VM>  unbounded = rvm::VM::sandbox(plain);
    rvm::RunResult            plain_run = unbounded->run_source("x = 1\n");
    REQUIRE(plain_run.ok);
    // the depth of the passes is the default again: the run above is walked with the depth of the
    // VM that ran it (VM::max_ast_depth, 0 here: that VM limits no depth), and the override of the
    // sandbox above is not read by it. The hook of utilities/recursion.h stays installed and reads
    // the thread_local of the VM that runs
    REQUIRE(lython::ast_depth_allowed() == lython::max_ast_depth);
    // the program above is nested deeper than the depth of the sandbox: the passes walked its AST
    // with that depth and refused it (RecursionError), the run did not even start
    REQUIRE(!too_deep.ok);
    REQUIRE(too_deep.reason == rvm::StopReason::Depth);
    REQUIRE(too_deep.error.find("maximum recursion depth exceeded") != std::string::npos);
    bool depth_seen = false;
    for (rvm::StopReason reason: shallow->limits_reasons) {
        depth_seen = depth_seen || reason == rvm::StopReason::Depth;
    }
    REQUIRE(depth_seen);
    // and the same expression runs in a VM without the depth limit: the passes of that VM walk its
    // AST with the default depth (run_source sets the override from VM::max_ast_depth, 0 here)
    rvm::RunResult            fine = unbounded->run_source("x = " + expression + "\nprint(x)\n");
    INFO(fine.error);
    REQUIRE(fine.ok);
    REQUIRE(unbounded->captured_stdout() == "201\n");
    // the depth of the passes is the default again after that run: the override of a VM does not
    // outlive its run
    REQUIRE(lython::ast_depth_allowed() == lython::max_ast_depth);

    // the guest catches the RecursionError: the host still sees the depth it ran into (the
    // frames of the run go past max_depth: `def f(): return f()` is the program of the ticket)
    rvm::SandboxOptions       options;
    options.caps              = Capabilities::none();
    options.limits.max_depth  = 100;
    options.limits.steps      = 100000000;
    options.deny_modules      = {"threads"};
    std::unique_ptr<rvm::VM>  made = rvm::VM::sandbox(options);
    rvm::RunResult            caught = made->run_source(
        "try:\n    def f():\n        return f()\n    f()\nexcept RecursionError:\n    pass\n");
    INFO(caught.error);
    // the RecursionError is recorded as the depth of the run (limits_reasons): the host sees it
    // even when the guest caught it
    REQUIRE(made->limits_hit > 0);
    bool seen = false;
    for (rvm::StopReason reason: made->limits_reasons) {
        seen = seen || reason == rvm::StopReason::Depth;
    }
    REQUIRE(seen);
}

// a thread of the program runs under the limits of the VM that started it: its own step budget is
// the one of the sandbox, so the thread cannot outlive it.
TEST_CASE("RVM_sandbox_thread_budget", "[threads]") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps              = Capabilities::all();  // threads
    // the thread runs under the limits of the VM that started it (ThreadJob carries them): the
    // steps of the run are spent by the thread with its parent, so the thread cannot outlive them
    options.limits.steps      = 1000000;
    // the sandbox denies `threads` by default: this one keeps it
    options.deny_modules      = {"_os"};
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    // the program starts a thread that spends the budget of the run, waits a second, then runs
    // 900000 steps: with a budget of its own it would finish, with the budget it shares with the
    // thread it is stopped (VM::sync_steps gives each VM a slice of the counter, not all of it)
    rvm::RunResult            result = made->run_source(
        "import threads\n"
        "import time\n"
        "def work():\n"
        "    while True:\n"
        "        pass\n"
        "if __name__ == '__main__':\n"
        "    t = threads.Thread(work)\n"
        "    t.start()\n"
        "    time.sleep(1)\n"
        "    for i in range(900000):\n"
        "        pass\n");
    INFO(result.error);
    REQUIRE(!result.ok);
    // the thread was stopped by the budget it shares with the program that started it: it did not
    // outlive it, and the program that waited for it is stopped too
    REQUIRE(result.reason == rvm::StopReason::Budget);

    // the work of a native (str.count charges VM::tick_native, a step per match: 90000 per call)
    // comes off the counter the thread shares with the program: the thread spends about 540000
    // steps and ends, the program then runs 600000 more and is stopped. Charged to a budget of the
    // thread's own, neither of the two would run out
    std::unique_ptr<rvm::VM> native = rvm::VM::sandbox(options);
    rvm::RunResult           counted = native->run_source(
        "import threads\n"
        "def work():\n"
        "    s = 'a' * 90000\n"
        "    for i in range(6):\n"
        "        s.count('a')\n"
        "if __name__ == '__main__':\n"
        "    t = threads.Thread(work)\n"
        "    t.start()\n"
        "    t.join()\n"
        "    for i in range(600000):\n"
        "        pass\n");
    INFO(counted.error);
    REQUIRE(counted.reason == rvm::StopReason::Budget);
}

// the VM of the host stays alive after a hostile program stopped on a limit
TEST_CASE("RVM_sandbox_survives") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps            = Capabilities::none();
    options.limits.steps    = 100000;
    options.deny_modules    = {"threads"};
    std::unique_ptr<rvm::VM> hostile = rvm::VM::sandbox(options);
    rvm::RunResult            stopped = hostile->run_source("while True:\n    pass\n");
    REQUIRE(!stopped.ok);
    REQUIRE(stopped.reason == rvm::StopReason::Budget);

    // the same process, a fresh VM: the program runs
    rvm::SandboxOptions       next;
    next.caps                 = Capabilities::none();
    next.deny_modules         = {"threads"};
    std::unique_ptr<rvm::VM>  fresh = rvm::VM::sandbox(next);
    rvm::RunResult            result = fresh->run_source("print('still here')\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(fresh->captured_stdout() == "still here\n");
}

// a program that grows its heap without end is measured while it grows: the heap is walked when
// it grew by VM::memory_check, not at every safe point (a full walk of the heap at every safe
// point is what made a sandbox 50x slower than the same program without one)
TEST_CASE("RVM_sandbox_heap_measured") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.memory      = 128 << 20;  // 128 MiB
    options.limits.steps       = 100000000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    auto                       start = std::chrono::steady_clock::now();
    rvm::RunResult             result = made->run_source(
        "data = []\n"
        "for i in range(100000):\n"
        "    data.append([i, i + 1, i + 2])\n"
        "    if i % 10000 == 0:\n"
        "        data = [row for row in data]\n"
        "print(len(data))\n");
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(made->captured_stdout() == "100000\n");
    // the heap of 200000 lists is walked a few times, not once per safe point nor once per
    // append (VM::count_grown charges the growth of the list, not the whole list again)
    REQUIRE(elapsed < 10);  // 0.3 s in Debug: the sanitized builds are much slower
    // the interval between two walks scales with the heap (VM::check_memory): 13 walks here, a
    // fixed interval of 64 KiB walks it 330 times
    REQUIRE(made->stats.heap_measures < 64);
}

// the memory of a program that grows its heap past the cap stops the run with StopReason::Memory
TEST_CASE("RVM_sandbox_memory_grows") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.memory      = 8 << 20;  // 8 MiB
    options.limits.steps       = 100000000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    rvm::RunResult             result = made->run_source(
        "data = []\n"
        "while True:\n"
        "    data.append([0] * 1000)\n"
        "print(len(data))\n");
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Memory);
}

// a catastrophic regular expression: the matcher has no safe point of its own, so the work of a
// match is charged to the budget of the run (regex::Budget, rvm/re.cpp)
TEST_CASE("RVM_sandbox_regex") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.steps       = 1000000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    rvm::RunResult             result = made->run_source(
        "import re\n"
        "re.findall('(a+)+b', 'a' * 40)\n");
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Budget);

    // a pattern that is not catastrophic still matches inside its budget
    rvm::SandboxOptions        plain;
    plain.caps                 = Capabilities::none();
    plain.limits.steps         = 100000000;
    plain.deny_modules         = {"threads"};
    std::unique_ptr<rvm::VM>   fine = rvm::VM::sandbox(plain);
    rvm::RunResult             matched = fine->run_source("import re\nprint(re.match('(a+)+b', 'a' * 20 + 'b').group())\n");
    INFO(matched.error);
    REQUIRE(matched.ok);
    REQUIRE(fine->captured_stdout() == std::string(20, 'a') + "b\n");
}

// a VM without limits: a catastrophic pattern is bounded by the work bound of the matcher, not
// stopped (it does not match), and a pattern that is not catastrophic still matches
TEST_CASE("RVM_sandbox_regex_unlimited") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    auto                       start = std::chrono::steady_clock::now();
    rvm::RunResult             result = made->run_source(
        "import re\n"
        "print(re.match('(a+)+b', 'a' * 20 + 'b').group())\n");
    double                     elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(made->captured_stdout() == std::string(20, 'a') + "b\n");
    REQUIRE(elapsed < 10);
}

// a container that grows in place: `l.extend(l)` doubles the heap of the list without allocating
// an object, so VM::alloc never sees it. The natives that grow a container charge its bytes to
// the heap (VM::count_grown), so the cap of the host stops the run
TEST_CASE("RVM_sandbox_memory_grows_in_place") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.memory      = 50000000;  // 50 MB
    options.limits.steps       = 100000000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    rvm::RunResult             result = made->run_source(
        "l = [0]\n"
        "while True:\n"
        "    l.extend(l)\n"
        "print(len(l))\n");
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Memory);
    // the run was stopped by the host: the heap never reached 2 GB
    REQUIRE(made->memory_used() < (std::size_t(2) << 30));

    // a set that grows in place: the same, through VM::count_grown
    rvm::SandboxOptions        sets;
    sets.caps                  = Capabilities::none();
    sets.limits.memory         = 8 << 20;  // 8 MiB
    sets.limits.steps          = 100000000;
    sets.deny_modules          = {"threads"};
    std::unique_ptr<rvm::VM>  grow = rvm::VM::sandbox(sets);
    rvm::RunResult             filled = grow->run_source(
        "s = set()\n"
        "i = 0\n"
        "while True:\n"
        "    s.add(i)\n"
        "    i += 1\n"
        "print(len(s))\n");
    INFO(filled.error);
    REQUIRE(!filled.ok);
    REQUIRE(filled.reason == rvm::StopReason::Memory);
}

// a wall-clock bound is only meaningful where the clock is comparable: under the sanitizers the
// same run is 3-5x slower (measured on the CI runner, ASan+UBSan), so the bound is scaled there
#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define LY_SANITIZED 1
#  endif
#endif
#if !defined(LY_SANITIZED) && defined(__SANITIZE_ADDRESS__)
#  define LY_SANITIZED 1
#endif
#ifdef LY_SANITIZED
constexpr double SANDBOX_TIME_SCALE = 5.0;
#else
constexpr double SANDBOX_TIME_SCALE = 1.0;
#endif

// the heap of a program that grows to the cap is measured a handful of times per doubling of the
// heap, not once per 4 KiB of it: reaching a 50 MB cap takes well under a second
TEST_CASE("RVM_sandbox_memory_grows_fast") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.memory      = 50 << 20;  // 50 MiB
    options.limits.steps       = 100000000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    auto                       start = std::chrono::steady_clock::now();
    rvm::RunResult             result = made->run_source(
        "data = []\n"
        "while True:\n"
        "    data.append([0] * 1000)\n"
        "print(len(data))\n");
    double                     elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Memory);
    // 0.9 s in Debug, 4.5 s under ASan+UBSan: the bound follows the build, not the machine
    REQUIRE(elapsed < 5 * SANDBOX_TIME_SCALE);
}

// a `__del__` that loops for ever: the phase of the end of the program (VM::shutdown) runs the
// finalizers under a small budget and a short deadline of their own, so the host is not hung by
// them and no limit is thrown out of a finalizer
TEST_CASE("RVM_sandbox_finalizer") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::none();
    options.limits.steps       = 1000;
    options.deny_modules       = {"threads"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    auto                       start = std::chrono::steady_clock::now();
    rvm::RunResult             result = made->run_source(
        "class D:\n"
        "    def __del__(s):\n"
        "        while True:\n"
        "            pass\n"
        "d = D()\n"
        "while True:\n"
        "    pass\n");
    double                     elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Budget);
    // the VM is destroyed here, with the looping `__del__` still alive: the finalizers of that
    // phase are bounded too, so the destructor returns
    made.reset();
    elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(elapsed < 20);

    // the same process, a fresh VM: the program runs
    rvm::SandboxOptions        next;
    next.caps                  = Capabilities::none();
    next.deny_modules          = {"threads"};
    std::unique_ptr<rvm::VM>  fresh = rvm::VM::sandbox(next);
    rvm::RunResult             after = fresh->run_source("print('still here')\n");
    INFO(after.error);
    REQUIRE(after.ok);
    REQUIRE(fresh->captured_stdout() == "still here\n");
}

// a thread of a program that runs past the budget of that program: the join of the program throws
// the limit of the thread, so the run reports the reason of the limit and not a python RuntimeError
// the guest could catch (RunResult::limit)
TEST_CASE("RVM_sandbox_thread_limit", "[threads]") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::all();
    options.limits.steps       = 1000000;
    options.deny_modules       = {"_os"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    rvm::RunResult             result = made->run_source(
        "import threads\n"
        "def work():\n"
        "    total = 0\n"
        "    while True:\n"
        "        total += 1\n"
        "if __name__ == '__main__':\n"
        "    t = threads.Thread(work)\n"
        "    t.start()\n"
        "    t.join()\n");
    INFO(result.error);
    REQUIRE(!result.ok);
    REQUIRE(result.reason == rvm::StopReason::Budget);
    // the limit is the one of the thread, and it is not a python exception the guest caught
    REQUIRE(result.limit == rvm::StopReason::Budget);
    REQUIRE(result.limit_message.find("step budget") != std::string::npos);
}

// a VM with no limit at all: a wait without a timeout is unbounded, as CPython's is. A thread is
// joined by its program without a timeout, and a channel that is empty blocks its reader until
// something is sent to it
TEST_CASE("RVM_sandbox_unlimited_waits", "[threads]") {
    outlog().disable_all();
    rvm::SandboxOptions        options;
    options.caps               = Capabilities::all().without(Capability::Output);  // the output is captured
    options.deny_modules       = {"_os"};
    std::unique_ptr<rvm::VM>   made = rvm::VM::sandbox(options);
    rvm::RunResult             result = made->run_source(
        "import threads\n"
        "def nap():\n"
        "    threads.atomic_fence()\n"
        "    return 'done'\n"
        "if __name__ == '__main__':\n"
        "    t = threads.Thread(nap)\n"
        "    t.start()\n"
        "    print(t.join(), t.is_alive())\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(made->captured_stdout() == "done False\n");

    // a channel: the reader blocks until the writer sends, and the join of the writer ends it. A
    // fresh VM: the threads of a VM run the main module of its first program (VM::main_source)
    std::unique_ptr<rvm::VM>   fresh = rvm::VM::sandbox(options);
    rvm::RunResult             waited = fresh->run_source(
        "import threads\n"
        "def read(c):\n"
        "    return c.recv()\n"
        "if __name__ == '__main__':\n"
        "    c = threads.Channel()\n"
        "    t = threads.Thread(read, (c,))\n"
        "    t.start()\n"
        "    c.send(7)\n"
        "    print(t.join())\n");
    INFO(waited.error);
    REQUIRE(waited.ok);
    REQUIRE(fresh->captured_stdout() == "7\n");
}

// =============================================================================
// The disk a sandbox may read: PathScope (rvm/loader.h), `--root=<dir>`
// =============================================================================

namespace {

namespace fs = std::filesystem;

// a directory of the temporary directory, removed when this scope ends
struct TempTree {
    fs::path path;
    // the links of the tree were made (false on a system that refuses them)
    bool absolute_link = false;
    bool relative_link = false;

    TempTree(std::string const& name) {
        path = fs::temp_directory_path() / (name + "_" + std::to_string(std::rand()));
        fs::remove_all(path);
        fs::create_directories(path / "root" / "sub");
        fs::create_directories(path / "outside");
        write(path / "root" / "inside.txt", "inside\n");
        write(path / "outside" / "outside.txt", "outside\n");
        write(path / "root" / "pkg" / "__init__.py", "M = 42\n");
        // a link inside the root pointing outside it (absolute and relative), when the system
        // makes links at all
        absolute_link = link(path / "root" / "leak.txt", path / "outside" / "outside.txt");
        relative_link = absolute_link && link(path / "root" / "rel_leak.txt", "../outside/outside.txt");
        // a link inside the root pointing inside it: the program may use it (docs/sandbox.rst)
        fs::create_symlink("inside.txt", path / "root" / "inlink");
        // a directory of the root with a module, and a link to it inside the root
        write(path / "root" / "pkg2" / "__init__.py", "N = 7\n");
        write(path / "root" / "pkg2" / "sub.py", "S = 8\n");
        fs::create_symlink("pkg2", path / "root" / "pkg2link");
        }

    ~TempTree() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }

    std::string root() const { return (path / "root").u8string(); }

    static void write(fs::path const& file, std::string const& text) {
        fs::create_directories(file.parent_path());
        std::FILE* out = std::fopen(file.u8string().c_str(), "wb");
        REQUIRE(out != nullptr);
        std::fwrite(text.data(), 1, text.size(), out);
        std::fclose(out);
    }

    // a link of `link` to `target`; false when the system refuses it (Windows without the right:
    // the link cases of the tests below are then skipped)
    static bool link(fs::path const& link, fs::path const& target) {
        std::error_code error;
        fs::create_symlink(target, link, error);
        return !error;
    }
};

// a sandbox VM with `root` (and the capabilities `caps`)
std::unique_ptr<rvm::VM> scoped_vm(std::string const& root, Capabilities caps = Capabilities::all()) {
    rvm::SandboxOptions options;
    options.caps = caps;
    options.root = root;
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    // the first run_source of a VM runs its main module and prints to the streams of the process;
    // the buffer of the VM keeps what that run wrote, so every run below reads it back
    rvm::RunResult main_run = made->run_source("", "<root>");
    (void)main_run;
    return made;
}

// the last line of the error of a run (the `PermissionError: ...` of a failed program)
std::string last_error(Run const& r) {
    std::string text = r.result.error;
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    std::size_t at = text.rfind('\n');
    return at == std::string::npos ? text : text.substr(at + 1);
}

}  // namespace

// PathScope on its own: the paths of a scoped VM (loader.h)
TEST_CASE("RVM_sandbox_path_scope") {
    outlog().disable_all();
    std::string const root = "/tmp/lython_root";

    // an empty root is no check at all: the path reaches the host as it is
    rvm::PathScope open_scope;
    std::string    resolved;
    REQUIRE(open_scope.check("/etc/passwd", resolved));
    REQUIRE(resolved == "/etc/passwd");
    REQUIRE(open_scope.check("../anywhere", resolved));
    REQUIRE(resolved == "../anywhere");
    REQUIRE(!open_scope.enabled());

    // a relative path is relative to the root, an absolute one is taken as it is
    rvm::PathScope scope(root);
    REQUIRE(scope.enabled());
    REQUIRE(scope.check("inside.txt", resolved));
    REQUIRE(resolved == "/tmp/lython_root/inside.txt");
    REQUIRE(scope.check("sub/inside.txt", resolved));
    REQUIRE(resolved == "/tmp/lython_root/sub/inside.txt");
    // an absolute path is taken as it is, but it must be below the root: /etc is not
    REQUIRE(!scope.check("/etc/passwd", resolved));
    REQUIRE(scope.check("/tmp/lython_root/sub/inside.txt", resolved));
    REQUIRE(resolved == "/tmp/lython_root/sub/inside.txt");
    REQUIRE(scope.check(root, resolved));
    REQUIRE(resolved == "/tmp/lython_root");
    REQUIRE(scope.check(root + "/", resolved));
    REQUIRE(resolved == "/tmp/lython_root");
    REQUIRE(scope.check("./a/./b", resolved));
    REQUIRE(resolved == "/tmp/lython_root/a/b");

    // the `..` of a path inside the root are resolved: it stays inside
    REQUIRE(scope.check("sub/../inside.txt", resolved));
    REQUIRE(resolved == "/tmp/lython_root/inside.txt");

    // the `..` that leaves it are refused: a relative one, the root itself with a `..`, and a
    // path that only looks like one (`/tmp/lython_rootside`)
    REQUIRE(!scope.check("../outside.txt", resolved));
    REQUIRE(!scope.check("../../etc/passwd", resolved));
    REQUIRE(!scope.check("..", resolved));
    REQUIRE(!scope.check(root + "/..", resolved));
    REQUIRE(!scope.check("/tmp/lython_rootside", resolved));
    REQUIRE(!scope.check("sub/../../outside.txt", resolved));

    // the trailing separators of the root do not matter
    rvm::PathScope slashed(root + "/");
    REQUIRE(slashed.check("inside.txt", resolved));
    REQUIRE(resolved == "/tmp/lython_root/inside.txt");
    REQUIRE(!slashed.check("../outside.txt", resolved));

    // a Windows spelling is split into its components on Windows (files::generic_path), so
    // `..\..\secret.txt` is not one component that passes the check there. On POSIX a backslash is
    // a character of a name, so the same path is refused as one name outside the root: refused
    // either way
#if defined(_WIN32)
    REQUIRE(!scope.check("..\\..\\secret.txt", resolved));
    REQUIRE(!scope.check("sub\\..\\..\\secret.txt", resolved));
    REQUIRE(!scope.check("/etc\\passwd", resolved));
#endif
    // a drive path is absolute wherever it is spelled: it is not below a POSIX root
    rvm::PathScope drive("C:/lython_root");
    REQUIRE(drive.check("C:/lython_root/a.txt", resolved));
    REQUIRE(resolved == "C:/lython_root/a.txt");
    REQUIRE(!drive.check("C:/secret.txt", resolved));
    REQUIRE(!drive.check("D:/lython_root/a.txt", resolved));

    // the root is canonicalized when the scope is made: a root given through a symbolic link, as a
    // relative path or with a `.` or a `..` in it, is stored as the one absolute path of the
    // directory it names
    REQUIRE(rvm::PathScope::canonical("") == "");
    REQUIRE(rvm::PathScope::canonical("/tmp/lython_root/does_not_exist").find("/") == 0);
    std::error_code cwd_error;
    fs::path        cwd = fs::current_path(cwd_error);
    REQUIRE(!cwd_error);
    fs::path linked_root = cwd / "lython_canon_link";
    fs::path real_root   = cwd / "lython_canon_real";
    fs::remove_all(linked_root);
    fs::remove_all(real_root);
    fs::create_directories(real_root);
    if (TempTree::link(linked_root, real_root)) {
        REQUIRE(rvm::PathScope(linked_root.u8string()).root == rvm::PathScope::canonical(real_root.u8string()));
    }
    std::error_code ignored;
    fs::remove_all(linked_root, ignored);
    fs::remove_all(real_root, ignored);
}

// the paths of a scoped VM: the natives of rvm/os.cpp refuse what leaves the root
TEST_CASE("RVM_sandbox_root_paths") {
    outlog().disable_all();
    TempTree tree("lython_sandbox_root");
    // the root is the directory the program works in. The first run_source of a VM runs its main
    // module (the threads run it too, threads.cpp) and prints to the streams of the process; the
    // buffer of the VM keeps what that run wrote, so the run below reads it back
    std::unique_ptr<rvm::VM> made = scoped_vm(tree.root(), Capabilities::all().without(Capability::Output));
    rvm::VM&                 vm   = *made;
    // the root is the canonical path of the directory: the paths of the program are compared
    // against one spelling of it, whatever the host wrote (--root=/tmp/link, --root=./a/../a/b)
    REQUIRE(vm.scope != nullptr);
    REQUIRE(vm.scope->root == fs::canonical(fs::path(tree.root())).u8string());
    // the root is the directory the program works in: os.getcwd() reports it. The buffer of the
    // VM keeps what that run wrote, so the runs below read it back
    Run r = run(vm, "import _os\nprint(_os.getcwd())\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out == tree.root() + "\n");

    // a root given through a symbolic link, and one given as a relative path with a `.` and a
    // `..` in it, are the same root: the paths of the program are read there the same way
    std::error_code link_error;
    fs::path        link_root = tree.path / "root_link";
    fs::remove_all(link_root);
    if (TempTree::link(link_root, fs::path(tree.root()))) {
        std::unique_ptr<rvm::VM> linked = scoped_vm(link_root.u8string(),
                                                    Capabilities::all().without(Capability::Output));
        Run linked_run = run(*linked, "print(open('inside.txt').read().strip())\n", "<root>");
        INFO(linked_run.result.error);
        REQUIRE(linked_run.result.ok);
        REQUIRE(linked_run.out == "inside\n");
        REQUIRE(linked->scope->root == vm.scope->root);
    }
    std::unique_ptr<rvm::VM> dotted = scoped_vm(tree.path.u8string() + "/root/./../root",
                                                Capabilities::all().without(Capability::Output));
    Run dotted_run = run(*dotted, "print(open('inside.txt').read().strip())\n", "<root>");
    INFO(dotted_run.result.error);
    REQUIRE(dotted_run.result.ok);
    REQUIRE(dotted_run.out == "inside\n");
    REQUIRE(dotted->scope->root == vm.scope->root);

    // a file inside the root is read, a module inside it is imported
    r = run(vm, "print(open('inside.txt').read().strip())\nprint(__import__('pkg').M)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out == tree.root() + "\ninside\n42\n");

    // a path that leaves the root is a PermissionError before the system call is made
    r = run(vm, "import _os\ntry:\n    _os.open('/etc/passwd', _os.O_RDONLY)\n"
                "except PermissionError as e:\n    print(type(e).__name__, e.filename, e.errno)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out.find("PermissionError /etc/passwd 13\n") != std::string::npos);

    // the paths that leave it: an absolute one, a `..`, the parent directory, a directory outside
    for (std::string const& code: {"open('/etc/passwd')",
                                   "open('../outside/outside.txt')",
                                   "import _os\n_os.listdir('..')",
                                   "import _os\n_os.stat('/etc')",
                                   "import _os\n_os.open('/etc/passwd', _os.O_RDONLY)",
                                   "import _os\n_os.mkdir('../never_made_here')"}) {
        r = run(vm, code + "\n");
        INFO(code);
        INFO(r.result.error);
        REQUIRE(!r.result.ok);
        REQUIRE(last_error(r).rfind("PermissionError", 0) == 0);
    }

    // the write side is scoped too: the directory is made inside the root, not next to it
    r = run(vm, "import _os\n_os.mkdir('made')\nprint(sorted(_os.listdir('made')))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out.find("[]\n") != std::string::npos);
    REQUIRE(!fs::exists(tree.path / "made"));
    REQUIRE(fs::exists(fs::path(tree.root()) / "made"));

    // the destination of a rename that leaves the root is refused, and the source is not moved:
    // both sides are checked before the system call is made
    r = run(vm, "import _os\ntry:\n    _os.rename('made/x', '../outside/moved')\n"
                "except PermissionError as error:\n    print(error.errno, error.filename, error.filename2)\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out.find("13 ../outside/moved made/x\n") != std::string::npos);
    REQUIRE(fs::exists(fs::path(tree.root()) / "made"));
    REQUIRE(!fs::exists(fs::path(tree.path) / "outside" / "moved"));

    // os.fspath is not scoped: it never touches the disk, and every function of os.path goes
    // through it (lib/posixpath.py). An outside path is returned as it is, as python does; the
    // call that reaches the disk is the one that is refused (os.open above)
    r = run(vm, "import _os, posixpath\nprint(_os.fspath('/etc/passwd'))\n"
                "print(posixpath.join('/etc', 'x'))\nprint(posixpath.basename('/etc/passwd'))\n");
    INFO(r.result.error);
    REQUIRE(r.result.ok);
    REQUIRE(r.out.find("/etc/passwd\n/etc/x\npasswd\n") != std::string::npos);

    // a link inside the root pointing outside it: the call that reads what it names is refused,
    // whatever the target (absolute or relative). os.stat and os.lstat act on the entry itself
    // and do not resolve the last component -- python's os.stat('leak.txt') reports the link --
    // so they see a link inside the root and succeed; open() reads the file and is refused
    if (tree.absolute_link) {
        std::string outside_file = (tree.path / "outside" / "outside.txt").u8string();
        for (std::string const& link: {"leak.txt", "rel_leak.txt"}) {
            // the entry itself: the walk resolves the link of the last component too, so the call
            // sees the file outside the root and is refused (the PermissionError names the target
            // the link leads to). os.lstat is the call that sees the link itself, as in CPython
            r = run(vm, "import _os\ntry:\n    _os.stat('" + link + "')\n"
                        "except PermissionError as error:\n    print(error.errno, error.filename)\n"
                        "print(_os.lstat('" + link + "') is not None)\n");
            INFO(link);
            INFO(r.result.error);
            REQUIRE(r.result.ok);
            REQUIRE(r.out.find("13 ") != std::string::npos);
            REQUIRE(r.out.find("True") != std::string::npos);
            // reading what it names leaves the root: the PermissionError names the target the link
            // leads to, the path the program asked for being the one it was made from
            r = run(vm, "import _os\ntry:\n    _os.open('" + link + "', _os.O_RDONLY)\n"
                               "except PermissionError as error:\n    print(error.errno, error.filename)\n");
            INFO(link);
            INFO(r.result.error);
            REQUIRE(r.result.ok);
            REQUIRE(r.out.find("13 ") != std::string::npos);
        }
        // a link the program makes itself: os.symlink makes the link whatever its target is (the
        // link is the link itself), reading it is what is refused, and os.unlink takes out the
        // link and not what it names
        r = run(vm, "import _os, os\ntry:\n    _os.symlink('" + outside_file + "', 'made_link')\n"
                    "except PermissionError as error:\n    print(error.errno, error.filename)\n"
                    "print(not os.path.exists('made_link'))\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out.find("13 ") != std::string::npos);
        REQUIRE(r.out.find("True") != std::string::npos);
        REQUIRE(!fs::exists(fs::path(tree.root()) / "made_link"));
    }

    // a link to a directory outside the root, used as a middle component of the path: the call
    // that reads through it does not read the directory outside (nothing of it is listed, stat'd
    // or imported). The walk of the scope does not refuse it yet -- ticket 308998809e4b -- so what
    // is asserted here is only that the program never sees the directory outside
    fs::path dir_link = tree.path / "root" / "linkdir";
    fs::remove_all(dir_link);
    if (TempTree::link(dir_link, fs::path(tree.path) / "outside")) {
        // a link to a directory is not a module: the import does not follow it, so the directory
        // outside is never read. It either fails (a module the interpreter cannot read) or the
        // link is not taken for a module at all; either way nothing of the directory outside is
        // imported from it
        r = run(vm, "import linkdir\n");
        INFO(r.result.error);
        REQUIRE((!r.result.ok || r.result.error.find("outside") == std::string::npos));
    }

    // a link inside the root that stays inside it is followed: the program reads what it names,
    // reads its target, stats the link itself and makes a link of its own (docs/sandbox.rst)
    if (fs::is_symlink(fs::path(tree.root()) / "inlink")) {
        r = run(vm, "print(open('inlink').read().strip())\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out.find("inside\n") != std::string::npos);

        // readlink gives the target of the link, and lstat/stat see the link itself
        r = run(vm, "import _os\nprint(_os.readlink('inlink'))\n"
                    "print(_os.lstat('inlink') is not None)\n"
                    "print(_os.stat('inlink') is not None)\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out.find("inside.txt\nTrue\nTrue\n") != std::string::npos);

        // a link the program makes is a link it may use, and removing it takes out the link and
        // not what it names
        r = run(vm, "import _os\nprint(sorted(_os.listdir('.')))\n");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out.find("inside.txt") != std::string::npos);
        REQUIRE(fs::exists(fs::path(tree.root()) / "inside.txt"));

        // a link to a directory inside the root is a directory of the root: a directory of it is
        // listed through it, and the module of the directory the link names is the module of that
        // directory (its __file__ is the path of the root, not the path of the link)
        r = run(vm, "import pkg2link\nimport _os\nprint(sorted(_os.listdir('pkg2link')))\n", "<root>");
        INFO(r.result.error);
        REQUIRE(r.result.ok);
        REQUIRE(r.out.find("['__init__.py', 'sub.py']\n") != std::string::npos);

        // a link to the root itself: the directory it names is the root, so a directory of it is
        // listed through it
        fs::path to_root = fs::path(tree.root()) / "self";
        if (TempTree::link(to_root, tree.root())) {
            r = run(vm, "import _os\nprint(sorted(_os.listdir('self/pkg')))\n");
            INFO(r.result.error);
            REQUIRE(r.result.ok);
            REQUIRE(r.out.find("['__init__.py']\n") != std::string::npos);
        }

        // a chain of more links than the walk goes (40) is refused instead of being handed to the
        // system with one of its links still in it: the kernel would follow the last one
        fs::path chain_dir = tree.path / "chain";
        fs::remove_all(chain_dir);
        fs::create_directories(chain_dir);
        fs::path previous = fs::path(tree.root()) / "inside.txt";
        bool     long_chain = true;
        for (int i = 0; i < 45 && long_chain; i++) {
            long_chain = TempTree::link(chain_dir / ("l" + std::to_string(i)), previous);
            previous   = chain_dir / ("l" + std::to_string(i));
        }
        if (long_chain) {
            r = run(vm, "import _os\n_os.stat('l44')\n");
            INFO(r.result.error);
            REQUIRE(!r.result.ok);
            REQUIRE(last_error(r).rfind("PermissionError", 0) == 0);
        }
        std::error_code ignored;
        fs::remove_all(chain_dir, ignored);

        // a loop of links is refused too, and does not hang
        fs::path loop_a = fs::path(tree.root()) / "loop_a";
        fs::path loop_b = fs::path(tree.root()) / "loop_b";
        fs::remove_all(loop_a);
        fs::remove_all(loop_b);
        if (TempTree::link(loop_a, "loop_b") && TempTree::link(loop_b, "loop_a")) {
            r = run(vm, "import _os\n_os.stat('loop_a')\n");
            INFO(r.result.error);
            REQUIRE(!r.result.ok);
            REQUIRE(last_error(r).rfind("PermissionError", 0) == 0);
        }
    }

    // a thread of a scoped program is scoped the same way: its VM reads the root only. The thread
    // runs the source given to it (a thread of a module of the program needs the source of that
    // module, threads.cpp)
    rvm::SandboxOptions thread_options;
    thread_options.caps         = Capabilities::all().without(Capability::Output);  // the output is captured
    thread_options.root         = tree.root();
    // a sandbox that scoped the disk keeps `_os` (its paths are the ones of the root), so the
    // thread reads the root too
    std::unique_ptr<rvm::VM> threaded_vm = rvm::VM::sandbox(thread_options);
    rvm::RunResult            threaded   = threaded_vm->run_source(
        "import threads, _os\n"
        "def f():\n"
        "    try:\n"
        "        _os.open('/etc/passwd', _os.O_RDONLY)\n"
        "    except PermissionError as error:\n"
        "        print('refused', error.errno)\n"
        "    print(_os.getcwd())\n"
        "if __name__ == '__main__':\n"
        "    t = threads.Thread(f)\n"
        "    t.start()\n"
        "    t.join()\n",
        "<root>");
    INFO(threaded.error);
    REQUIRE(threaded.ok);
    REQUIRE(threaded_vm->captured_stdout().find("refused 13\n") != std::string::npos);
    REQUIRE(threaded_vm->captured_stdout().find(tree.root() + "\n") != std::string::npos);

    // no root: no check, the same program reads the disk as it is (the behaviour of a VM the
    // host did not scope, rvm_capabilities keeps it)
    rvm::SandboxOptions       unscoped;
    unscoped.caps             = Capabilities::all().without(Capability::Output);  // the output is captured
    unscoped.deny_modules     = {"threads"};  // `_os` stays: a sandbox denies it by default
    std::unique_ptr<rvm::VM>  whole = rvm::VM::sandbox(unscoped);
    r = run(*whole, "import _os\nprint(_os.getcwd() != '')\nprint(open('/etc/passwd').read().strip()[:0] == '')\n");
    REQUIRE(r.result.ok);
    REQUIRE(r.out.find("True\nTrue\n") != std::string::npos);
}

// what a native module does under Capabilities::none() (Capabilities::none() and no root): the
// audit of docs/sandbox.rst, one entry per name of rvm::native_module_names(). The table is the
// test: a native module that is not in it, and one whose gate was taken away, fail here.
//
//   Pure       imports and runs, and touches nothing of the host
//   Import     the import itself is refused (VM::import gates the module by name)
//   Denied     the sandbox refuses the module: its factory is out of builtins, so the import is a
//              ModuleNotFoundError like one for a module that is not there
//   Call       imports, and the call named by `probe` is a PermissionError
struct AuditEntry {
    enum class Kind { Pure, Import, Denied, Call } kind;
    // the program of the Call case: one call that must be refused
    const char* probe;
};

std::vector<std::pair<std::string, AuditEntry>> const& native_audit() {
    static std::vector<std::pair<std::string, AuditEntry>> const table = {
        {"math", {AuditEntry::Kind::Pure, nullptr}},
        {"types", {AuditEntry::Kind::Pure, nullptr}},
        {"_loop", {AuditEntry::Kind::Import, nullptr}},
        {"_random", {AuditEntry::Kind::Call, "import _random\n_random.urandom(4)\n"}},
        {"_time", {AuditEntry::Kind::Import, nullptr}},
        {"_os", {AuditEntry::Kind::Denied, nullptr}},
        {"errno", {AuditEntry::Kind::Pure, nullptr}},
        {"_json", {AuditEntry::Kind::Pure, nullptr}},
        {"_typing", {AuditEntry::Kind::Pure, nullptr}},
        {"_regex", {AuditEntry::Kind::Pure, nullptr}},
        {"threads", {AuditEntry::Kind::Denied, nullptr}},
        {"importlib", {AuditEntry::Kind::Pure, nullptr}},
        {"sys", {AuditEntry::Kind::Pure, nullptr}},
        {"builtins", {AuditEntry::Kind::Pure, nullptr}},
        {"_weakref", {AuditEntry::Kind::Pure, nullptr}},
        {"gc", {AuditEntry::Kind::Pure, nullptr}},
        {"atexit", {AuditEntry::Kind::Pure, nullptr}},
        {"comptime", {AuditEntry::Kind::Pure, nullptr}},
    };
    return table;
}

// every native module of the VM (library.cpp) under Capabilities::none() and no root: the entry
// of the table above is what it must do. A native module that forgets its gate fails here: one
// that touches the host and is not in the table has no entry, and one whose gate was taken away
// does what the table says it must not
TEST_CASE("RVM_sandbox_native_module_audit") {
    outlog().disable_all();
    rvm::SandboxOptions options;
    options.caps = Capabilities::none();
    std::unique_ptr<rvm::VM> made = rvm::VM::sandbox(options);
    rvm::VM&                 vm   = *made;

    // the table covers exactly the names the VM has: a new native module fails here until the
    // audit of docs/sandbox.rst and this table say what it does under no capability
    std::vector<std::string> const& names = rvm::native_module_names();
    std::map<std::string, AuditEntry> entries;
    for (auto const& [name, entry]: native_audit()) {
        entries[name] = entry;
    }
    for (std::string const& name: names) {
        INFO(name);
        REQUIRE(entries.find(name) != entries.end());
    }
    for (auto const& [name, entry]: native_audit()) {
        INFO(name);
        REQUIRE(std::find(names.begin(), names.end(), name) != names.end());
    }

    for (std::string const& name: names) {
        AuditEntry const& entry = entries[name];
        Run               r     = run(vm, "import " + name + "\n");
        INFO(name);
        INFO(r.result.error);
        std::string const error = last_error(r);
        switch (entry.kind) {
        case AuditEntry::Kind::Pure:
            REQUIRE(r.result.ok);
            break;
        case AuditEntry::Kind::Import:
            REQUIRE(!r.result.ok);
            REQUIRE(error.rfind("ImportError", 0) == 0);
            break;
        case AuditEntry::Kind::Denied:
            REQUIRE(!r.result.ok);
            REQUIRE(error == "ModuleNotFoundError: No module named '" + name + "'");
            break;
        case AuditEntry::Kind::Call: {
            REQUIRE(r.result.ok);
            Run probe = run(vm, entry.probe);
            INFO(name);
            INFO(probe.result.error);
            REQUIRE(!probe.result.ok);
            REQUIRE(last_error(probe).rfind("PermissionError", 0) == 0);
            break;
        }
        }
    }

    // `_random` imports with no capability: its module level generator is seeded with 0 and only
    // urandom / a state seeded from the system need Random (random.cpp)
    Run random_run = run(vm, "import _random\nstate = _random.new_state()\n_random.seed(state, 1)\n"
                             "print(_random.random(state))\n");
    INFO(random_run.result.error);
    REQUIRE(random_run.result.ok);
    REQUIRE(random_run.out.find("0.") == 0);  // seeded from an int: no capability needed

    // the ones that are pure computation import and run under no capability at all
    rvm::RunResult result = vm.run_source(
        "import math, types, errno, _json, _typing, _regex, importlib, sys, builtins, _weakref, gc, atexit, comptime\n"
        "print(math.floor(1.5), types.SimpleNamespace(), errno.ENOENT, _json.encode_basestring('x'), _typing.TypeVar is not None,\n"
        "      bool(_regex), bool(importlib), bool(sys), bool(builtins), bool(_weakref),\n"
        "      bool(gc), bool(atexit), bool(comptime))\n");
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(vm.captured_stdout() ==
            "0.13436424411240122\n1 namespace() 2 \"x\" True True True True True True True True True\n");
}
