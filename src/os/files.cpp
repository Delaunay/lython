#include "files/files.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern char** environ;

namespace lython {
namespace files {

namespace {

int64_t nanoseconds(struct timespec const& ts) { return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec; }

void convert(struct stat const& st, Stat& out) {
    out.mode  = uint32_t(st.st_mode);
    out.ino   = uint64_t(st.st_ino);
    out.dev   = uint64_t(st.st_dev);
    out.nlink = uint64_t(st.st_nlink);
    out.uid   = uint32_t(st.st_uid);
    out.gid   = uint32_t(st.st_gid);
    out.size  = int64_t(st.st_size);
#if defined(__APPLE__)
    out.atime_ns = nanoseconds(st.st_atimespec);
    out.mtime_ns = nanoseconds(st.st_mtimespec);
    out.ctime_ns = nanoseconds(st.st_ctimespec);
#else
    out.atime_ns = nanoseconds(st.st_atim);
    out.mtime_ns = nanoseconds(st.st_mtim);
    out.ctime_ns = nanoseconds(st.st_ctim);
#endif
}

}  // namespace

int open(std::string const& path, int flags, int mode, int& fd) {
    if (path.find('\0') != std::string::npos) {
        return EINVAL;
    }
    do {
        fd = ::open(path.c_str(), flags | O_CLOEXEC, mode);
    } while (fd < 0 && errno == EINTR);
    return fd < 0 ? errno : 0;
}

int read(int fd, std::size_t size, std::string& out) {
    std::size_t start = out.size();
    out.resize(start + size);
    ssize_t n;
    do {
        n = ::read(fd, &out[start], size);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        int err = errno;
        out.resize(start);
        return err;
    }
    out.resize(start + std::size_t(n));
    return 0;
}

int write(int fd, std::string_view data, std::size_t& written) {
    ssize_t n;
    do {
        n = ::write(fd, data.data(), data.size());
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        written = 0;
        return errno;
    }
    written = std::size_t(n);
    return 0;
}

int write_all(int fd, std::string_view data) {
    while (!data.empty()) {
        std::size_t written = 0;
        if (int err = write(fd, data, written)) {
            return err;
        }
        data.remove_prefix(written);
    }
    return 0;
}

int lseek(int fd, int64_t offset, int whence, int64_t& position) {
    off_t pos = ::lseek(fd, off_t(offset), whence);
    if (pos == off_t(-1)) {
        return errno;
    }
    position = int64_t(pos);
    return 0;
}

int close(int fd) {
    // the descriptor is released even when close(2) fails (EINTR included): no retry
    return ::close(fd) != 0 ? errno : 0;
}

int ftruncate(int fd, int64_t size) {
    int r;
    do {
        r = ::ftruncate(fd, off_t(size));
    } while (r != 0 && errno == EINTR);
    return r != 0 ? errno : 0;
}

int fstat(int fd, Stat& out) {
    struct stat st;
    if (::fstat(fd, &st) != 0) {
        return errno;
    }
    convert(st, out);
    return 0;
}

bool isatty(int fd) { return ::isatty(fd) != 0; }

int stat(std::string const& path, Stat& out, bool follow_symlinks) {
    if (path.find('\0') != std::string::npos) {
        return EINVAL;
    }
    struct stat st;
    int         r = follow_symlinks ? ::stat(path.c_str(), &st) : ::lstat(path.c_str(), &st);
    if (r != 0) {
        return errno;
    }
    convert(st, out);
    return 0;
}

int listdir(std::string const& path, std::vector<std::string>& names) {
    DIR* dir = ::opendir(path.c_str());
    if (dir == nullptr) {
        return errno;
    }
    errno = 0;
    while (struct dirent* entry = ::readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0) {
            names.emplace_back(entry->d_name);
        }
        errno = 0;
    }
    int err = errno;
    ::closedir(dir);
    return err;
}

int getcwd(std::string& out) {
    std::string buffer(256, '\0');
    for (;;) {
        if (::getcwd(&buffer[0], buffer.size()) != nullptr) {
            out = buffer.c_str();
            return 0;
        }
        if (errno != ERANGE) {
            return errno;
        }
        buffer.resize(buffer.size() * 2);
    }
}

int mkdir(std::string const& path, int mode) { return ::mkdir(path.c_str(), mode_t(mode)) != 0 ? errno : 0; }
int rmdir(std::string const& path) { return ::rmdir(path.c_str()) != 0 ? errno : 0; }
int unlink(std::string const& path) { return ::unlink(path.c_str()) != 0 ? errno : 0; }
int rename(std::string const& src, std::string const& dst) {
    return ::rename(src.c_str(), dst.c_str()) != 0 ? errno : 0;
}

int chmod(std::string const& path, int mode, bool follow_symlinks) {
    int flags = follow_symlinks ? 0 : AT_SYMLINK_NOFOLLOW;
    return ::fchmodat(AT_FDCWD, path.c_str(), mode_t(mode), flags) != 0 ? errno : 0;
}

int utime(std::string const& path, int64_t atime_ns, int64_t mtime_ns, bool now, bool follow_symlinks) {
    struct timespec times[2];
    times[0].tv_sec  = time_t(atime_ns / 1000000000);
    times[0].tv_nsec = long(atime_ns % 1000000000);
    times[1].tv_sec  = time_t(mtime_ns / 1000000000);
    times[1].tv_nsec = long(mtime_ns % 1000000000);
    for (struct timespec& t: times) {
        if (t.tv_nsec < 0) {
            t.tv_sec -= 1;
            t.tv_nsec += 1000000000;
        }
    }
    int flags = follow_symlinks ? 0 : AT_SYMLINK_NOFOLLOW;
    return ::utimensat(AT_FDCWD, path.c_str(), now ? nullptr : times, flags) != 0 ? errno : 0;
}

int access(std::string const& path, int mode, bool& ok) {
    ok = ::access(path.c_str(), mode) == 0;
    return 0;
}

int symlink(std::string const& target, std::string const& link) {
    return ::symlink(target.c_str(), link.c_str()) != 0 ? errno : 0;
}

int link(std::string const& src, std::string const& dst) {
    return ::link(src.c_str(), dst.c_str()) != 0 ? errno : 0;
}

int readlink(std::string const& path, std::string& out) {
    std::string buffer(256, '\0');
    for (;;) {
        ssize_t n = ::readlink(path.c_str(), &buffer[0], buffer.size());
        if (n < 0) {
            return errno;
        }
        if (std::size_t(n) < buffer.size()) {
            out.assign(buffer.data(), std::size_t(n));
            return 0;
        }
        buffer.resize(buffer.size() * 2);
    }
}

int read_file(std::string const& path, std::string& out) {
    int fd = -1;
    if (int err = open(path, O_RDONLY, 0, fd)) {
        return err;
    }
    out.clear();
    int err = 0;
    for (;;) {
        std::size_t before = out.size();
        if ((err = read(fd, 65536, out)) != 0 || out.size() == before) {
            break;
        }
    }
    close(fd);
    return err;
}

bool is_directory(uint32_t mode) { return S_ISDIR(mode); }
bool is_regular(uint32_t mode) { return S_ISREG(mode); }
bool is_symlink(uint32_t mode) { return S_ISLNK(mode); }

std::vector<std::pair<std::string, std::string>> environment() {
    std::vector<std::pair<std::string, std::string>> out;
    for (char** entry = environ; entry != nullptr && *entry != nullptr; entry++) {
        char const* eq = std::strchr(*entry, '=');
        // python skips the entries without '=' (and an empty name: '=C:' on Windows)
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

#define LY_CONSTANT(name) {#name, name}

std::vector<Constant> const& open_flags() {
    static const std::vector<Constant> flags = {
        LY_CONSTANT(O_RDONLY), LY_CONSTANT(O_WRONLY), LY_CONSTANT(O_RDWR),   LY_CONSTANT(O_APPEND),
        LY_CONSTANT(O_CREAT),  LY_CONSTANT(O_EXCL),   LY_CONSTANT(O_TRUNC),  LY_CONSTANT(O_NONBLOCK),
        LY_CONSTANT(O_NOCTTY), LY_CONSTANT(O_SYNC),   LY_CONSTANT(O_CLOEXEC),
#ifdef O_DIRECTORY
        LY_CONSTANT(O_DIRECTORY),
#endif
#ifdef O_NOFOLLOW
        LY_CONSTANT(O_NOFOLLOW),
#endif
#ifdef O_DSYNC
        LY_CONSTANT(O_DSYNC),
#endif
#ifdef O_ACCMODE
        LY_CONSTANT(O_ACCMODE),
#endif
    };
    return flags;
}

std::vector<Constant> const& errno_names() {
    static const std::vector<Constant> names = {
        LY_CONSTANT(EPERM),   LY_CONSTANT(ENOENT),       LY_CONSTANT(ESRCH),       LY_CONSTANT(EINTR),
        LY_CONSTANT(EIO),     LY_CONSTANT(ENXIO),        LY_CONSTANT(E2BIG),       LY_CONSTANT(ENOEXEC),
        LY_CONSTANT(EBADF),   LY_CONSTANT(ECHILD),       LY_CONSTANT(EAGAIN),      LY_CONSTANT(ENOMEM),
        LY_CONSTANT(EACCES),  LY_CONSTANT(EFAULT),       LY_CONSTANT(EBUSY),       LY_CONSTANT(EEXIST),
        LY_CONSTANT(EXDEV),   LY_CONSTANT(ENODEV),       LY_CONSTANT(ENOTDIR),     LY_CONSTANT(EISDIR),
        LY_CONSTANT(EINVAL),  LY_CONSTANT(ENFILE),       LY_CONSTANT(EMFILE),      LY_CONSTANT(ENOTTY),
        LY_CONSTANT(ETXTBSY), LY_CONSTANT(EFBIG),        LY_CONSTANT(ENOSPC),      LY_CONSTANT(ESPIPE),
        LY_CONSTANT(EROFS),   LY_CONSTANT(EMLINK),       LY_CONSTANT(EPIPE),       LY_CONSTANT(EDOM),
        LY_CONSTANT(ERANGE),  LY_CONSTANT(EDEADLK),      LY_CONSTANT(ENAMETOOLONG), LY_CONSTANT(ENOLCK),
        LY_CONSTANT(ENOSYS),  LY_CONSTANT(ENOTEMPTY),    LY_CONSTANT(ELOOP),       LY_CONSTANT(EWOULDBLOCK),
        LY_CONSTANT(ENOMSG),  LY_CONSTANT(EIDRM),        LY_CONSTANT(ENOSTR),      LY_CONSTANT(ENODATA),
        LY_CONSTANT(ETIME),   LY_CONSTANT(ENOSR),        LY_CONSTANT(ENOLINK),     LY_CONSTANT(EPROTO),
        LY_CONSTANT(EBADMSG), LY_CONSTANT(EOVERFLOW),    LY_CONSTANT(EILSEQ),      LY_CONSTANT(ENOTSOCK),
        LY_CONSTANT(EDESTADDRREQ), LY_CONSTANT(EMSGSIZE), LY_CONSTANT(EPROTOTYPE), LY_CONSTANT(ENOPROTOOPT),
        LY_CONSTANT(EPROTONOSUPPORT), LY_CONSTANT(EOPNOTSUPP), LY_CONSTANT(EAFNOSUPPORT), LY_CONSTANT(EADDRINUSE),
        LY_CONSTANT(EADDRNOTAVAIL), LY_CONSTANT(ENETDOWN), LY_CONSTANT(ENETUNREACH), LY_CONSTANT(ENETRESET),
        LY_CONSTANT(ECONNABORTED), LY_CONSTANT(ECONNRESET), LY_CONSTANT(ENOBUFS), LY_CONSTANT(EISCONN),
        LY_CONSTANT(ENOTCONN), LY_CONSTANT(ETIMEDOUT), LY_CONSTANT(ECONNREFUSED), LY_CONSTANT(EHOSTUNREACH),
        LY_CONSTANT(EALREADY), LY_CONSTANT(EINPROGRESS), LY_CONSTANT(ESTALE), LY_CONSTANT(EDQUOT),
        LY_CONSTANT(ECANCELED), LY_CONSTANT(EOWNERDEAD), LY_CONSTANT(ENOTRECOVERABLE),
#ifdef ESHUTDOWN
        LY_CONSTANT(ESHUTDOWN),
#endif
#ifdef ENOTSUP
        LY_CONSTANT(ENOTSUP),
#endif
    };
    return names;
}

#undef LY_CONSTANT

std::string strerror(int err) { return std::strerror(err); }

}  // namespace files
}  // namespace lython
