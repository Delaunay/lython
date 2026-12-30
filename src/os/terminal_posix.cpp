#include "os/terminal.h"

#include <cerrno>
#include <sys/ioctl.h>
#include <unistd.h>

namespace lython {
namespace os {

void binary_stdio() {}  // POSIX has no text mode
void binary_stdin() {}

bool isatty(int fd) { return ::isatty(fd) != 0; }

int terminal_size(int fd, int& columns, int& lines) {
#if defined(TIOCGWINSZ) && !defined(__EMSCRIPTEN__)
    struct winsize size;
    if (::ioctl(fd, TIOCGWINSZ, &size) != 0) {
        return errno;
    }
    columns = int(size.ws_col);
    lines   = int(size.ws_row);
    return 0;
#else
    (void)fd;
    (void)columns;
    (void)lines;
    return ENOTTY;
#endif
}

}  // namespace os
}  // namespace lython
