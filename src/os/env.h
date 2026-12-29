#pragma once

// The environment variables of the process (os.environ, os.putenv / os.unsetenv)
//
//   env_posix.cpp    environ, setenv(3) / unsetenv(3)
//   env_windows.cpp  _environ, _putenv_s

#include <string>
#include <utility>
#include <vector>

namespace lython {
namespace os {

// the variables, in the order of the system; the entries without '=' or with an empty name
// ('=C:' on Windows) are skipped, as python does
std::vector<std::pair<std::string, std::string>> environment();
// 0 or the errno of the failure (EINVAL: an empty name, or one with '=')
int setenv(std::string const& name, std::string const& value);
int unsetenv(std::string const& name);

}  // namespace os
}  // namespace lython
