#include "os/files.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// The files layer on POSIX systems (linux, macOS, the file system of emscripten): see files.h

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

std::string generic_path(std::string const& path) { return path; }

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

int mkdir(std::string const& path, int mode) { return ::mkdir(path.c_str(), mode_t(mode)) != 0 ? errno : 0; }
int rmdir(std::string const& path) { return ::rmdir(path.c_str()) != 0 ? errno : 0; }
int unlink(std::string const& path) { return ::unlink(path.c_str()) != 0 ? errno : 0; }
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

bool is_directory(uint32_t mode) { return S_ISDIR(mode); }
bool is_regular(uint32_t mode) { return S_ISREG(mode); }
bool is_symlink(uint32_t mode) { return S_ISLNK(mode); }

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

#undef LY_CONSTANT

int access_mode(int flags) { return flags & O_ACCMODE; }

}  // namespace files
}  // namespace lython
