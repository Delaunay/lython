//
// Where the VM finds the standard library (library.h)
//

#include "rvm/library.h"
#include "rvm/frozen.h"
#include "rvm/loader.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace lython {
namespace rvm {

namespace fs = std::filesystem;

static std::string existing_dir(fs::path const& dir) {
    std::error_code error;
    if (!fs::is_directory(dir, error)) {
        return "";
    }
    fs::path canonical = fs::weakly_canonical(dir, error);
    return (error ? dir : canonical).generic_string();
}

// the path of the running executable, empty when unknown
static fs::path executable_path() {
    std::error_code error;
#if defined(__linux__)
    fs::path exe = fs::read_symlink("/proc/self/exe", error);
    return error ? fs::path() : exe;
#elif defined(__APPLE__)
    char     buffer[4096];
    uint32_t size = sizeof(buffer);
    return _NSGetExecutablePath(buffer, &size) == 0 ? fs::path(buffer) : fs::path();
#elif defined(_WIN32)
    char  buffer[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    return n > 0 && n < MAX_PATH ? fs::path(std::string(buffer, n)) : fs::path();
#else
    return fs::path();
#endif
}

static std::string find_library_dir() {
#if defined(__EMSCRIPTEN__)
    // no disk: the library is compiled into the module (LY_EMBED_STDLIB)
    return "";
#else
    if (char const* home = std::getenv("LYTHONHOME")) {
        for (char const* sub: {"lib", "share/lython/lib"}) {
            std::string dir = existing_dir(fs::path(home) / sub);
            if (!dir.empty()) {
                return dir;
            }
        }
        return "";
    }
    fs::path exe = executable_path();
    if (!exe.empty()) {
        fs::path bin = exe.parent_path();
        for (fs::path const& candidate: {bin / "lib", bin / ".." / "share" / "lython" / "lib"}) {
            std::string dir = existing_dir(candidate);
            if (!dir.empty()) {
                return dir;
            }
        }
    }
#if defined(LY_LIBRARY_DIR)
    return existing_dir(fs::path(LY_LIBRARY_DIR));
#else
    return "";
#endif
#endif
}

std::string const& default_library_dir() {
    static std::string const dir = find_library_dir();
    return dir;
}

// the factories registered as `__native_module_<name>` in builtins.cpp (math ... builtins, and
// comptime, the lython only module of the code builders whose factory, comptime::module_comptime,
// is defined in comptime/builders.cpp), in weakref.cpp (_weakref, gc, atexit). This is the single
// list of the native modules: sema binds them through provides_module without reading a file
// (ImportLib::runtime_module), the VM imports them without a loader (VM::import); the wasm host
// adds `__native_module__js` (src/wasm/api.cpp), a platform specific native outside of this list.
// tests/rvm_library_test.cpp checks the list against the factories the VM registers.
static std::vector<std::string> const& names() {
    static std::vector<std::string> const natives = {
        "math",     "types",    "_loop",       "_random", "_time",  "_os",
        "errno",    "_json",    "_typing",     "_regex",  "threads", "importlib",
        "sys",      "builtins", "_weakref",    "gc",      "atexit",  "comptime",
    };
    return natives;
}

std::vector<std::string> const& native_module_names() {
    return names();
}

bool is_native_module(std::string const& name) {
    for (std::string const& native: names()) {
        if (name == native) {
            return true;
        }
    }
    return false;
}

bool provides_module(std::string const& name) {
    if (is_native_module(name) || find_frozen(name) != nullptr) {
        return true;
    }
    std::string const& dir = default_library_dir();
    if (dir.empty()) {
        return false;
    }
    LibraryLoader library(dir);
    ModuleSource  source;
    return library.find(name, {}, source);
}

bool module_source(std::string const& name, std::string& code, std::string& file) {
    // the frozen modules: their source is compiled into the binary
    if (FrozenModule const* frozen = find_frozen(name)) {
        code = frozen->source;
        file = "<frozen " + name + ">";
        return true;
    }
    // the modules of the standard library on the disk
    std::string const& dir = default_library_dir();
    if (dir.empty()) {
        return false;
    }
    LibraryLoader library(dir);
    ModuleSource  source;
    if (!library.find(name, {}, source)) {
        return false;
    }
    code = source.code;
    file = source.file;
    return true;
}

}  // namespace rvm
}  // namespace lython
