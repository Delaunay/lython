#include "os/process.h"

#include <filesystem>
#include <unistd.h>

#if defined(__APPLE__)
#    include <mach-o/dyld.h>
#endif

namespace lython {
namespace os {

char const* platform() {
#if defined(__EMSCRIPTEN__)
    return "emscripten";
#elif defined(__APPLE__)
    return "darwin";
#elif defined(__FreeBSD__)
    return "freebsd";
#else
    return "linux";
#endif
}

int64_t pid() { return int64_t(::getpid()); }

std::string executable_path() {
#if defined(__EMSCRIPTEN__)
    // no executable: the module runs in node or a browser
    return std::string();
#elif defined(__APPLE__)
    char     buffer[4096];
    uint32_t size = sizeof(buffer);
    return _NSGetExecutablePath(buffer, &size) == 0 ? std::string(buffer) : std::string();
#else
    std::error_code       error;
    std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::string() : exe.u8string();
#endif
}

}  // namespace os
}  // namespace lython
