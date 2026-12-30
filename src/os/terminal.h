#pragma once

// The terminal of a file descriptor
//
//   terminal_posix.cpp    isatty(3), ioctl(TIOCGWINSZ)
//   terminal_windows.cpp  _isatty, GetConsoleScreenBufferInfo

namespace lython {
namespace os {

bool isatty(int fd);
// stdout and stderr write the bytes as they are: '\n' is '\n' on every system (the CRT of Windows
// opens them in text mode, '\n' written as \r\n). stdin stays as it is: the text mode of Windows
// reads a \r\n as '\n', the same result. A program calls it once
void binary_stdio();
// stdin reads the bytes as they are (Windows: no \r\n read as \n, no ^Z read as the end of the
// file). For the protocols on stdin (`lython lsp`, `lython mcp`), whose messages are counted in
// bytes; a console reader keeps the text mode
void binary_stdin();
// the size of the terminal of fd: 0, or the errno of the failure (ENOTTY: not a terminal)
int terminal_size(int fd, int& columns, int& lines);

}  // namespace os
}  // namespace lython
