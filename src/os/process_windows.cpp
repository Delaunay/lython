#include "os/process.h"
#include "os/files.h"

#include <filesystem>
#include <windows.h>

namespace lython {
namespace os {

int64_t pid() { return int64_t(GetCurrentProcessId()); }

char const* platform() { return "win32"; }

std::string executable_path() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, &buffer[0], DWORD(buffer.size()));
        if (n == 0) {
            return std::string();
        }
        if (n < buffer.size()) {
            buffer.resize(n);
            return files::generic_path(std::filesystem::path(buffer).u8string());
        }
        buffer.resize(buffer.size() * 2);
    }
}

}  // namespace os
}  // namespace lython
