#pragma once

// The running process
//
//   process_posix.cpp    getpid, /proc/self/exe (linux), _NSGetExecutablePath (macOS)
//   process_windows.cpp  GetCurrentProcessId, GetModuleFileNameW

#include <cstdint>
#include <string>

namespace lython {
namespace os {

int64_t pid();
// the path of the running executable, empty when unknown (WebAssembly)
std::string executable_path();

}  // namespace os
}  // namespace lython
