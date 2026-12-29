#include "os/files.h"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <crtdbg.h>
#include <cstring>
#include <direct.h>
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utime.h>

// The files layer on Windows, with the CRT of MSVC (see files.h). The paths are UTF-8: they are
// widened for the _w* functions. The descriptors are binary (no \r\n translation) and not
// inherited by the child processes (O_CLOEXEC of POSIX).

namespace lython {
namespace files {

namespace {

std::wstring wide(std::string const& path) { return std::filesystem::u8path(path).wstring(); }

void convert(struct _stat64 const& st, Stat& out) {
    out.mode     = uint32_t(st.st_mode);
    out.ino      = uint64_t(st.st_ino);
    out.dev      = uint64_t(st.st_dev);
    out.nlink    = uint64_t(st.st_nlink);
    out.uid      = uint32_t(st.st_uid);
    out.gid      = uint32_t(st.st_gid);
    out.size     = int64_t(st.st_size);
    out.atime_ns = int64_t(st.st_atime) * 1000000000;
    out.mtime_ns = int64_t(st.st_mtime) * 1000000000;
    out.ctime_ns = int64_t(st.st_ctime) * 1000000000;
}

// the permission bits of POSIX as the CRT knows them: readable always, writable or not
int permission(int mode) { return (mode & 0200) ? (_S_IREAD | _S_IWRITE) : _S_IREAD; }

// The CRT calls the invalid parameter handler, which ends the process, for a descriptor that is
// not open; python wants EBADF (os.fstat of a closed file). While a guard lives, the calls of this
// thread that check a descriptor return -1 with errno = EBADF instead
void ignore_invalid_parameter(wchar_t const*, wchar_t const*, wchar_t const*, unsigned, uintptr_t) {}

thread_local int checking_descriptor = 0;

#ifdef _DEBUG
// the debug CRT reports the bad descriptor first (an assertion dialog, nobody clicks it on a CI
// runner): the reports of a checked call are dropped
int drop_report(int, char*, int* result) {
    if (checking_descriptor == 0) {
        return 0;  // not ours: the next hook, the default report
    }
    *result = 0;  // do not break into the debugger
    return 1;  // handled
}
int drop_report_w(int, wchar_t*, int* result) {
    if (checking_descriptor == 0) {
        return 0;  // not ours: the next hook, the default report
    }
    *result = 0;
    return 1;  // handled
}
struct ReportHooks {
    ReportHooks() {
        _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, drop_report);
        _CrtSetReportHookW2(_CRT_RPTHOOK_INSTALL, drop_report_w);
    }
};
ReportHooks const report_hooks;
#endif

struct CheckedDescriptor {
    _invalid_parameter_handler previous;

    CheckedDescriptor(): previous(_set_thread_local_invalid_parameter_handler(ignore_invalid_parameter)) {
        checking_descriptor += 1;
    }
    ~CheckedDescriptor() {
        checking_descriptor -= 1;
        _set_thread_local_invalid_parameter_handler(previous);
    }
};

// one call of the CRT reads / writes at most INT_MAX bytes
unsigned chunk(std::size_t size) { return unsigned(size < std::size_t(INT_MAX) ? size : std::size_t(INT_MAX)); }

}  // namespace

std::string generic_path(std::string const& path) {
    std::string out = path;
    for (char& c: out) {
        if (c == '\\') {
            c = '/';
        }
    }
    return out;
}

int open(std::string const& path, int flags, int mode, int& fd) {
    if (path.find('\0') != std::string::npos) {
        return EINVAL;
    }
    fd = ::_wopen(wide(path).c_str(), flags | _O_BINARY | _O_NOINHERIT, permission(mode));
    return fd < 0 ? errno : 0;
}

int read(int fd, std::size_t size, std::string& out) {
    CheckedDescriptor guard;
    std::size_t start = out.size();
    out.resize(start + size);
    int n = ::_read(fd, &out[start], chunk(size));
    if (n < 0) {
        int err = errno;
        out.resize(start);
        return err;
    }
    out.resize(start + std::size_t(n));
    return 0;
}

int write(int fd, std::string_view data, std::size_t& written) {
    CheckedDescriptor guard;
    int n = ::_write(fd, data.data(), chunk(data.size()));
    if (n < 0) {
        written = 0;
        return errno;
    }
    written = std::size_t(n);
    return 0;
}

int lseek(int fd, int64_t offset, int whence, int64_t& position) {
    CheckedDescriptor guard;
    __int64 pos = ::_lseeki64(fd, offset, whence);
    if (pos < 0) {
        return errno;
    }
    position = int64_t(pos);
    return 0;
}

int close(int fd) {
    CheckedDescriptor guard;
    return ::_close(fd) != 0 ? errno : 0;
}

int ftruncate(int fd, int64_t size) {
    CheckedDescriptor guard;
    return int(::_chsize_s(fd, size));
}

int fstat(int fd, Stat& out) {
    CheckedDescriptor guard;
    struct _stat64 st;
    if (::_fstat64(fd, &st) != 0) {
        return errno;
    }
    convert(st, out);
    return 0;
}

// the CRT follows the links: lstat is stat
int stat(std::string const& path, Stat& out, bool) {
    if (path.find('\0') != std::string::npos) {
        return EINVAL;
    }
    struct _stat64 st;
    if (::_wstat64(wide(path).c_str(), &st) != 0) {
        return errno;
    }
    convert(st, out);
    return 0;
}

int mkdir(std::string const& path, int) { return ::_wmkdir(wide(path).c_str()) != 0 ? errno : 0; }
int rmdir(std::string const& path) { return ::_wrmdir(wide(path).c_str()) != 0 ? errno : 0; }
int unlink(std::string const& path) { return ::_wunlink(wide(path).c_str()) != 0 ? errno : 0; }

int chmod(std::string const& path, int mode, bool) {
    return ::_wchmod(wide(path).c_str(), permission(mode)) != 0 ? errno : 0;
}

// the CRT keeps whole seconds
int utime(std::string const& path, int64_t atime_ns, int64_t mtime_ns, bool now, bool) {
    auto seconds = [](int64_t ns) { return ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000); };
    struct __utimbuf64 times;
    times.actime  = seconds(atime_ns);
    times.modtime = seconds(mtime_ns);
    return ::_wutime64(wide(path).c_str(), now ? nullptr : &times) != 0 ? errno : 0;
}

// X_OK has no meaning for the CRT (it rejects the mode): existence, read and write are checked
int access(std::string const& path, int mode, bool& ok) {
    ok = ::_waccess(wide(path).c_str(), mode & 06) == 0;
    return 0;
}

bool is_directory(uint32_t mode) { return (mode & _S_IFMT) == _S_IFDIR; }
bool is_regular(uint32_t mode) { return (mode & _S_IFMT) == _S_IFREG; }
// _stat64 reports the target of a link, never the link
bool is_symlink(uint32_t) { return false; }

std::vector<Constant> const& open_flags() {
    static const std::vector<Constant> flags = {
        {"O_RDONLY", _O_RDONLY},     {"O_WRONLY", _O_WRONLY},       {"O_RDWR", _O_RDWR},
        {"O_APPEND", _O_APPEND},     {"O_CREAT", _O_CREAT},         {"O_EXCL", _O_EXCL},
        {"O_TRUNC", _O_TRUNC},       {"O_BINARY", _O_BINARY},       {"O_TEXT", _O_TEXT},
        {"O_NOINHERIT", _O_NOINHERIT}, {"O_TEMPORARY", _O_TEMPORARY}, {"O_SHORT_LIVED", _O_SHORT_LIVED},
        {"O_SEQUENTIAL", _O_SEQUENTIAL}, {"O_RANDOM", _O_RANDOM},
    };
    return flags;
}

int access_mode(int flags) { return flags & (_O_RDONLY | _O_WRONLY | _O_RDWR); }

}  // namespace files
}  // namespace lython
