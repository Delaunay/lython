#pragma once

// What a VM may do outside of pure computation, granted when it is created.
//
// The same mechanism serves the command line (everything), the compile time VMs (macros,
// constant folding: nothing, so the evaluation is deterministic and reproducible) and the
// WebAssembly playground (no disk, no process). The natives and the importer check them: a
// missing capability is a PermissionError (or an ImportError for a gated module), never a
// silent access.
//
//  FileRead     the disk: imports from sys.path (DiskFileSystem), the source lines of the
//               tracebacks, os.listdir / stat / getcwd, open() for reading (rvm/os.cpp)
//  FileWrite    the changes of the disk: open() for writing, os.mkdir / remove / rename ...
//  Output       the process' stdout / stderr: without it print() and sys.stdout / sys.stderr
//               write to buffers kept by the VM (VM::captured_stdout / captured_stderr), unless
//               the host sets VM::out / VM::err
//  Clock        the time module (_time): wall clock, monotonic clocks, sleep, local time
//  Random       the randomness of the system: os.urandom, random.seed() / Random() seeded by
//               the system (the module level generator of `random` is then seeded with 0)
//  EventLoop    asyncio and its event loop (_loop)
//  Environment  sys.argv (the arguments of the process; sys.argv is [''] without it),
//               os.environ (an empty dict without it), os.putenv / getpid
//  Input        the standard input of the process: input(), os.read(0)
//  Exit         sys.exit() / exit() / quit() (SystemExit asks the host to end the process)
//  Threads      starting VMs on other threads (threads.Thread.start: a PermissionError)
//  Network      the sockets of the event loop: asyncio.open_connection / start_server (_loop's
//               tcp_connect / tcp_listen)

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace lython {
namespace rvm {

enum class Capability : uint32_t
{
    FileRead    = 1u << 0,
    Output      = 1u << 1,
    Clock       = 1u << 2,
    Random      = 1u << 3,
    EventLoop   = 1u << 4,
    Environment = 1u << 5,
    Exit        = 1u << 6,
    Threads     = 1u << 7,
    FileWrite   = 1u << 8,
    Input       = 1u << 9,
    Network     = 1u << 10,
};

// the name of a capability in the error messages ("clock", "event loop", ...)
const char* capability_name(Capability cap);

// the capabilities and the names a host grants them by (`lython rvm --allow=FileRead,Output`,
// Session.setCapabilities(["file_read", ...])): the single list, src/rvm/capabilities.cpp
typedef std::pair<const char*, Capability> CapabilityName;
std::vector<CapabilityName> const& capability_names();

// the same capabilities under the names the wasm JS API prints back (ly.capabilities(),
// Session.capabilities()): snake_case, "file_read", "event_loop", ... -- the names of the JS API
// before the capability names were shared with the command line. Granting takes either spelling
// (parse_capability below), printing takes these.
std::vector<CapabilityName> const& capability_js_names();

// the capability of the name (`FileRead`, `file_read`, `file-read`: the case, the '_' and the
// '-' do not matter); std::invalid_argument when there is none
Capability parse_capability(std::string const& name);

struct Capabilities {
    uint32_t bits = 0;

    constexpr Capabilities() = default;
    constexpr explicit Capabilities(uint32_t b): bits(b) {}
    constexpr Capabilities(std::initializer_list<Capability> caps) {
        for (Capability c: caps) {
            bits |= uint32_t(c);
        }
    }

    // `lython rvm`, the repl
    static constexpr Capabilities all() { return Capabilities(~uint32_t(0)); }
    // nothing but computation (and the standard library: frozen or its directory, library.h)
    static constexpr Capabilities none() { return Capabilities(); }
    // the VMs running at compile time: deterministic, no access to the host
    static constexpr Capabilities comptime() { return none(); }

    constexpr bool has(Capability c) const { return (bits & uint32_t(c)) != 0; }

    constexpr Capabilities with(Capability c) const { return Capabilities(bits | uint32_t(c)); }
    constexpr Capabilities without(Capability c) const { return Capabilities(bits & ~uint32_t(c)); }
};

}  // namespace rvm
}  // namespace lython
