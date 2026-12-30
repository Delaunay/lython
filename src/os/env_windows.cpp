#include "os/env.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>

// The CRT's copy of the environment (_environ, kept in step with _putenv_s). Setting a variable
// to the empty string removes it: python on Windows does the same.

namespace lython {
namespace os {

std::vector<std::pair<std::string, std::string>> environment() {
    std::vector<std::pair<std::string, std::string>> out;
    for (char** entry = _environ; entry != nullptr && *entry != nullptr; entry++) {
        char const* eq = std::strchr(*entry, '=');
        if (eq == nullptr || eq == *entry) {
            continue;
        }
        out.emplace_back(std::string(*entry, std::size_t(eq - *entry)), std::string(eq + 1));
    }
    return out;
}

int setenv(std::string const& name, std::string const& value) {
    if (name.empty() || name.find('=') != std::string::npos) {
        return EINVAL;
    }
    return int(::_putenv_s(name.c_str(), value.c_str()));
}

int unsetenv(std::string const& name) {
    if (name.empty() || name.find('=') != std::string::npos) {
        return EINVAL;
    }
    return int(::_putenv_s(name.c_str(), ""));
}

}  // namespace os
}  // namespace lython
