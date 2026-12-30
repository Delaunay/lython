#pragma once

// Why a run stopped, and what a sandbox grants (VM::sandbox).
//
// A sandbox is a VM made for a program the host does not trust:
//
//   * the capabilities it grants (SandboxOptions::caps, none by default: pure computation)
//   * the hard limits of its run (SandboxOptions::limits: steps, memory, wall time, output,
//     recursion depth, the size of the objects the natives build)
//   * the native modules it refuses (SandboxOptions::deny_modules: `import <name>` then raises
//     a ModuleNotFoundError, like a module that is not there)
//
// A limit is a C++ exception (`LimitError`) that carries no TValue: the unwinder passes it
// through every frame, no python `except` clause can catch it, and run_module records it as the
// `reason` of its RunResult. The guest is not shown where the host stopped it: `error` is one
// line, without a traceback.
//
// The limits themselves (the safe points that check them) are the next part of the ticket;
// `ResourceLimits` holds every field and the VM applies the ones it has today.

#include "rvm/capabilities.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

// why a run stopped (RunResult::reason)
enum class StopReason {
    // the program ran to its end
    Finished,
    // an exception the program did not catch
    Exception,
    // sys.exit(): the exit status of the process (RunResult::exit_code)
    Exit,
    // the step budget of the VM ran out
    Budget,
    // the VM ran out of memory
    Memory,
    // the wall time of the run is over
    Time,
    // the program wrote more than its output budget
    Output,
    // the recursion went deeper than the VM allows
    Depth,
    // a limit or a host error the VM did not expect
    Internal,
};

const char* stop_reason_name(StopReason reason);

// The hard limits of a run; every one is off by default (0 / false).
struct ResourceLimits {
    // the safe points (a call, a backward jump) the VM may take
    int64_t     steps = 0;
    // the bytes of the VM heap (estimated)
    std::size_t memory = 0;
    // the wall time of the run, in seconds
    double      seconds = 0;
    // the recursion depth (0: keep VM::max_depth)
    int         max_depth = 0;
    // the largest object a native builds (0: keep VM::max_object_size)
    std::size_t max_object_size = 0;
    // the bytes written to the output of the VM (stdout + stderr)
    std::size_t output = 0;
};

// What a sandbox grants and what it refuses (VM::sandbox)
struct SandboxOptions {
    // the capabilities of the VM: none by default (`--sandbox`), everything with `--allow=all`
    Capabilities caps;
    ResourceLimits limits;
    // FileRead / FileWrite scoped to this directory (empty: no scoping)
    std::string root;
    // the native modules refused (`import <name>`: a ModuleNotFoundError)
    std::vector<std::string> deny_modules;
};

// a limit of the host stopped the run: no TValue, no python `except` clause can catch it
struct LimitError {
    StopReason  reason;
    std::string message;
};

}  // namespace rvm
}  // namespace lython