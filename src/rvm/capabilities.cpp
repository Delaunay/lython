//
// The names of the capabilities (capabilities.h): the error messages of the VM and the hosts
// that grant them by name (`lython rvm --allow=FileRead,Output`, the wasm JS API).
//

#include "rvm/capabilities.h"

#include <cctype>
#include <stdexcept>
#include <vector>

namespace lython {
namespace rvm {

const char* capability_name(Capability cap) {
    switch (cap) {
    case Capability::FileRead: return "file read";
    case Capability::Output: return "output";
    case Capability::Clock: return "clock";
    case Capability::Random: return "random";
    case Capability::EventLoop: return "event loop";
    case Capability::Environment: return "environment";
    case Capability::Exit: return "exit";
    case Capability::Threads: return "threads";
    case Capability::FileWrite: return "file write";
    case Capability::Input: return "input";
    case Capability::Network: return "network";
    }
    return "?";
}

// the names a host grants a capability by: `FileRead`, `file_read` and `output` all work (the
// comparison ignores the case, the '_' and the '-')
std::vector<std::pair<const char*, Capability>> const& capability_names() {
    static std::vector<std::pair<const char*, Capability>> const names = {
        {"FileRead", Capability::FileRead},
        {"Output", Capability::Output},
        {"Clock", Capability::Clock},
        {"Random", Capability::Random},
        {"EventLoop", Capability::EventLoop},
        {"Environment", Capability::Environment},
        {"Exit", Capability::Exit},
        {"Threads", Capability::Threads},
        {"FileWrite", Capability::FileWrite},
        {"Input", Capability::Input},
        {"Network", Capability::Network},
    };
    return names;
}

// the names the wasm JS API prints back (ly.capabilities(), Session.capabilities()): the same
// list as capability_names(), in snake_case, the spelling the JS API had before the names were
// shared with the command line. Granting accepts both (parse_capability).
std::vector<std::pair<const char*, Capability>> const& capability_js_names() {
    static std::vector<std::pair<const char*, Capability>> const names = {
        {"file_read", Capability::FileRead},
        {"output", Capability::Output},
        {"clock", Capability::Clock},
        {"random", Capability::Random},
        {"event_loop", Capability::EventLoop},
        {"environment", Capability::Environment},
        {"exit", Capability::Exit},
        {"threads", Capability::Threads},
        {"file_write", Capability::FileWrite},
        {"input", Capability::Input},
        {"network", Capability::Network},
    };
    return names;
}

namespace {

// the name without its case, its '_' and its '-'
std::string capability_key(std::string const& name) {
    std::string key;
    key.reserve(name.size());
    for (char c: name) {
        if (c == '_' || c == '-') {
            continue;
        }
        key += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return key;
}

}  // namespace

Capability parse_capability(std::string const& name) {
    std::string key = capability_key(name);
    for (auto const& [text, cap]: capability_names()) {
        if (key == capability_key(text)) {
            return cap;
        }
    }
    throw std::invalid_argument("unknown capability: " + name);
}

}  // namespace rvm
}  // namespace lython