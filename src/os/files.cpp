#include "os/files.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <system_error>

// The part of the files layer that is the same on every system (see files.h)

namespace lython {
namespace files {

namespace fs = std::filesystem;

namespace {

// an errno value: std::filesystem reports the error of the system (a Win32 code on Windows),
// its portable condition is the errno
int errno_of(std::error_code const& error) {
    std::error_condition condition = error.default_error_condition();
    return condition.category() == std::generic_category() ? condition.value() : EIO;
}

fs::path path_of(std::string const& path) { return fs::u8path(path); }

}  // namespace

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

int listdir(std::string const& path, std::vector<std::string>& names) {
    std::error_code error;
    for (fs::directory_iterator it(path_of(path), error), end; !error && it != end; it.increment(error)) {
        names.push_back(it->path().filename().u8string());  // a name: no separator
    }
    if (error) {
        // a file: ENOTDIR on every system (Windows says ERROR_DIRECTORY, an EINVAL)
        std::error_code ignored;
        if (fs::exists(path_of(path), ignored) && !fs::is_directory(path_of(path), ignored)) {
            return ENOTDIR;
        }
        return errno_of(error);
    }
    return 0;
}

int getcwd(std::string& out) {
    std::error_code error;
    fs::path        cwd = fs::current_path(error);
    if (error) {
        return errno_of(error);
    }
    out = generic_path(cwd.u8string());
    return 0;
}

// replaces dst when it exists (os.replace)
int rename(std::string const& src, std::string const& dst) {
    std::error_code error;
    fs::rename(path_of(src), path_of(dst), error);
    return error ? errno_of(error) : 0;
}

int readlink(std::string const& path, std::string& out) {
    std::error_code error;
    fs::path        target = fs::read_symlink(path_of(path), error);
    if (error) {
        return errno_of(error);
    }
    out = generic_path(target.u8string());
    return 0;
}

int symlink(std::string const& target, std::string const& link) {
    std::error_code error;
    // a link to a directory is a directory link on Windows (the same call elsewhere)
    if (fs::is_directory(path_of(target), error)) {
        fs::create_directory_symlink(path_of(target), path_of(link), error);
    } else {
        fs::create_symlink(path_of(target), path_of(link), error);
    }
    return error ? errno_of(error) : 0;
}

int link(std::string const& src, std::string const& dst) {
    std::error_code error;
    fs::create_hard_link(path_of(src), path_of(dst), error);
    return error ? errno_of(error) : 0;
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

#define LY_CONSTANT(name) {#name, name}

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
        LY_CONSTANT(EALREADY), LY_CONSTANT(EINPROGRESS), LY_CONSTANT(ECANCELED), LY_CONSTANT(EOWNERDEAD), LY_CONSTANT(ENOTRECOVERABLE),
// not defined everywhere (the CRT of MSVC has no ESTALE / EDQUOT / ESHUTDOWN)
#ifdef ESTALE
        LY_CONSTANT(ESTALE),
#endif
#ifdef EDQUOT
        LY_CONSTANT(EDQUOT),
#endif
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
