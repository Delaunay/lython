#pragma once

// The terminal of a file descriptor
//
//   terminal_posix.cpp    isatty(3), ioctl(TIOCGWINSZ)
//   terminal_windows.cpp  _isatty, GetConsoleScreenBufferInfo

namespace lython {
namespace os {

bool isatty(int fd);
// the size of the terminal of fd: 0, or the errno of the failure (ENOTTY: not a terminal)
int terminal_size(int fd, int& columns, int& lines);

}  // namespace os
}  // namespace lython
