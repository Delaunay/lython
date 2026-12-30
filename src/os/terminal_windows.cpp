#include "os/terminal.h"

#include <cerrno>
#include <fcntl.h>
#include <io.h>
#include <windows.h>

namespace lython {
namespace os {

bool isatty(int fd) { return ::_isatty(fd) != 0; }

void binary_stdio() {
    ::_setmode(1, _O_BINARY);
    ::_setmode(2, _O_BINARY);
}

void binary_stdin() { ::_setmode(0, _O_BINARY); }

int terminal_size(int fd, int& columns, int& lines) {
    HANDLE handle = HANDLE(::_get_osfhandle(fd));
    if (handle == INVALID_HANDLE_VALUE) {
        return EBADF;
    }
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(handle, &info)) {
        return ENOTTY;
    }
    columns = int(info.srWindow.Right - info.srWindow.Left + 1);
    lines   = int(info.srWindow.Bottom - info.srWindow.Top + 1);
    return 0;
}

}  // namespace os
}  // namespace lython
