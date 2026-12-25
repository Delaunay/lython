//
// The registry of the stdlib modules written in python (frozen.h)
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

FrozenModule const* find_frozen(std::string const& name) {
    for (std::size_t i = 0; i < frozen_module_count; i++) {
        if (name == frozen_modules[i].name) {
            return &frozen_modules[i];
        }
    }
    return nullptr;
}

char const* frozen_source(std::string const& name) {
    FrozenModule const* mod = find_frozen(name);
    return mod != nullptr ? mod->source : "";
}

// the factories registered as `__native_module_<name>` in builtins.cpp
static const char* const native_modules[] = {
    "math",  "types", "abc",   "asyncio", "_loop",   "_random",   "_time",   "_os",
    "errno", "_json", "_typing", "_regex", "threads", "importlib", "sys", "builtins",
    "_weakref", "gc", "atexit",
};

bool provides_module(std::string const& name) {
    for (const char* native: native_modules) {
        if (name == native) {
            return true;
        }
    }
    return find_frozen(name) != nullptr;
}

}  // namespace rvm
}  // namespace lython
