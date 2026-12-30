#include "os/env.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>

extern char** environ;

namespace lython {
namespace os {

std::vector<std::pair<std::string, std::string>> environment() {
    std::vector<std::pair<std::string, std::string>> out;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; entry++) {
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
    return ::setenv(name.c_str(), value.c_str(), 1) != 0 ? errno : 0;
}

int unsetenv(std::string const& name) {
    if (name.empty() || name.find('=') != std::string::npos) {
        return EINVAL;
    }
    return ::unsetenv(name.c_str()) != 0 ? errno : 0;
}

}  // namespace os
}  // namespace lython
