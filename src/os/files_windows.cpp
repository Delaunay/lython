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
#include <windows.h>

// The files layer on Windows, with the CRT of MSVC (see files.h). The paths are UTF-8: they are
// widened for the _w* functions. The descriptors are binary (no \r\n translation) and not
// inherited by the child processes (O_CLOEXEC of POSIX).
//
// The semantics are POSIX's where Windows can give them: the files are opened with every share
// mode, so an open file can be removed (unlink uses the POSIX disposition: the name goes at once,
// the data with the last handle), and lstat sees the symbolic links.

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

// S_IFLNK of POSIX (python's stat.S_ISLNK), the CRT has none
constexpr uint32_t mode_symlink = 0xA000;

// a GetLastError as an errno
int errno_of(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_PATHNAME:
    case ERROR_INVALID_NAME: return ENOENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
    case ERROR_PRIVILEGE_NOT_HELD: return EACCES;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return EEXIST;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_DIRECTORY: return ENOTDIR;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return ENOMEM;
    case ERROR_INVALID_HANDLE: return EBADF;
    case ERROR_NOT_SUPPORTED: return ENOTSUP;
    default: return EINVAL;
    }
}

constexpr DWORD share_all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// FILETIME (100 ns since 1601) as ns since 1970
int64_t unix_ns(FILETIME const& time) {
    int64_t ticks = (int64_t(time.dwHighDateTime) << 32) | int64_t(time.dwLowDateTime);
    return (ticks - 116444736000000000LL) * 100;
}

// st_ino / st_dev / st_nlink: the CRT gives 0, 0 and 1 (os.path.samefile, shutil, hard links need
// them), the handle knows the file index, the volume and the links
void identity(HANDLE handle, Stat& out) {
    BY_HANDLE_FILE_INFORMATION info = {};
    if (handle != INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle, &info)) {
        out.ino   = (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        out.dev   = info.dwVolumeSerialNumber;
        out.nlink = info.nNumberOfLinks;
    }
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
    // CreateFileW instead of _wopen: _wopen does not share the file for deletion
    DWORD access = GENERIC_READ;
    switch (flags & (_O_RDONLY | _O_WRONLY | _O_RDWR)) {
    case _O_WRONLY: access = GENERIC_WRITE; break;
    case _O_RDWR: access = GENERIC_READ | GENERIC_WRITE; break;
    default: break;
    }
    DWORD creation = OPEN_EXISTING;
    if (flags & _O_CREAT) {
        creation = (flags & _O_EXCL) ? CREATE_NEW : (flags & _O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS;
    } else if (flags & _O_TRUNC) {
        creation = TRUNCATE_EXISTING;
    }
    DWORD attributes = (flags & _O_CREAT) && !(mode & 0200) ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL;
    if (flags & _O_TEMPORARY) {
        attributes |= FILE_FLAG_DELETE_ON_CLOSE;
        access |= DELETE;
    }
    if (flags & _O_SHORT_LIVED) {
        attributes |= FILE_ATTRIBUTE_TEMPORARY;
    }
    if (creation == OPEN_EXISTING && access == GENERIC_READ) {
        attributes |= FILE_FLAG_BACKUP_SEMANTICS;  // a directory opens to read, like open(2)
    }
    if (flags & _O_SEQUENTIAL) {
        attributes |= FILE_FLAG_SEQUENTIAL_SCAN;
    } else if (flags & _O_RANDOM) {
        attributes |= FILE_FLAG_RANDOM_ACCESS;
    }
    // no SECURITY_ATTRIBUTES: the handle is not inherited
    HANDLE handle = CreateFileW(wide(path).c_str(), access, share_all, nullptr, creation, attributes, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        DWORD found = GetFileAttributesW(wide(path).c_str());
        if (error == ERROR_ACCESS_DENIED && found != INVALID_FILE_ATTRIBUTES && (found & FILE_ATTRIBUTE_DIRECTORY)) {
            return EISDIR;  // open(2) of a directory to write
        }
        return errno_of(error);
    }
    int crt = flags & _O_APPEND;
    if ((flags & (_O_RDONLY | _O_WRONLY | _O_RDWR)) == _O_RDONLY) {
        crt |= _O_RDONLY;
    }
    fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(handle), crt);
    if (fd < 0) {
        int err = errno;
        CloseHandle(handle);
        return err;
    }
    return 0;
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
    identity(reinterpret_cast<HANDLE>(::_get_osfhandle(fd)), out);
    return 0;
}

// stat follows the links (the CRT); lstat (follow_symlinks false) sees them
int stat(std::string const& path, Stat& out, bool follow_symlinks) {
    if (path.find('\0') != std::string::npos) {
        return EINVAL;
    }
    if (!follow_symlinks) {
        // lstat: the link itself, its size is the length of its target (POSIX)
        std::wstring name       = wide(path);
        DWORD        attributes = GetFileAttributesW(name.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            HANDLE handle = CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (handle == INVALID_HANDLE_VALUE) {
                return errno_of(GetLastError());
            }
            FILE_ATTRIBUTE_TAG_INFO          tag  = {};
            BY_HANDLE_FILE_INFORMATION       info = {};
            bool known = GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) &&
                         GetFileInformationByHandle(handle, &info);
            CloseHandle(handle);
            if (known && tag.ReparseTag == IO_REPARSE_TAG_SYMLINK) {
                std::error_code       error;
                std::filesystem::path target = std::filesystem::read_symlink(std::filesystem::path(name), error);
                out          = Stat();
                out.mode     = mode_symlink | 0777;
                out.nlink    = info.nNumberOfLinks;
                out.ino      = (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
                out.dev      = info.dwVolumeSerialNumber;
                out.size     = error ? 0 : int64_t(target.u8string().size());
                out.atime_ns = unix_ns(info.ftLastAccessTime);
                out.mtime_ns = unix_ns(info.ftLastWriteTime);
                out.ctime_ns = unix_ns(info.ftCreationTime);
                return 0;
            }
        }
    }
    struct _stat64 st;
    std::wstring name = wide(path);
    if (::_wstat64(name.c_str(), &st) != 0) {
        return errno;
    }
    convert(st, out);
    HANDLE handle = CreateFileW(name.c_str(), FILE_READ_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    identity(handle, out);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }
    return 0;
}

int mkdir(std::string const& path, int) { return ::_wmkdir(wide(path).c_str()) != 0 ? errno : 0; }
int rmdir(std::string const& path) { return ::_wrmdir(wide(path).c_str()) != 0 ? errno : 0; }
// the POSIX disposition (Windows 10 1607+, NTFS): the name goes now even when the file is open,
// the data with its last handle; a read-only file is removed like on POSIX. FILE_DISPOSITION_INFO_EX
// is declared by the recent SDKs only: its values are spelled here
int unlink(std::string const& path) {
    HANDLE handle = CreateFileW(wide(path).c_str(), DELETE | FILE_READ_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return errno_of(GetLastError());
    }
    BY_HANDLE_FILE_INFORMATION info = {};
    if (GetFileInformationByHandle(handle, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(handle);
        return EISDIR;  // unlink(2) of linux; rmdir removes a directory
    }
    struct {
        ULONG flags;
    } disposition_ex                                  = {0x1 | 0x2 | 0x10};  // DELETE | POSIX_SEMANTICS | IGNORE_READONLY_ATTRIBUTE
    FILE_INFO_BY_HANDLE_CLASS const file_disposition_ex = FILE_INFO_BY_HANDLE_CLASS(21);  // FileDispositionInfoEx
    BOOL done = SetFileInformationByHandle(handle, file_disposition_ex, &disposition_ex, sizeof(disposition_ex));
    if (!done) {
        // a file system without the POSIX disposition (FAT): the name goes with the last handle
        FILE_DISPOSITION_INFO disposition = {TRUE};
        done = SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition));
    }
    DWORD error = done ? 0 : GetLastError();
    CloseHandle(handle);
    return done ? 0 : errno_of(error);
}

int chmod(std::string const& path, int mode, bool) {
    return ::_wchmod(wide(path).c_str(), permission(mode)) != 0 ? errno : 0;
}

// SetFileTime: directories too (_wutime64 cannot open them), 100 ns precision
int utime(std::string const& path, int64_t atime_ns, int64_t mtime_ns, bool now, bool follow_symlinks) {
    DWORD  flags  = FILE_FLAG_BACKUP_SEMANTICS | (follow_symlinks ? 0 : FILE_FLAG_OPEN_REPARSE_POINT);
    HANDLE handle = CreateFileW(wide(path).c_str(), FILE_WRITE_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return errno_of(GetLastError());
    }
    auto file_time = [](int64_t ns) {
        // floor division: a time before 1970 rounds down like the seconds of POSIX
        int64_t  ticks = (ns >= 0 ? ns / 100 : -((-ns + 99) / 100)) + 116444736000000000LL;
        FILETIME time;
        time.dwLowDateTime  = DWORD(uint64_t(ticks) & 0xFFFFFFFF);
        time.dwHighDateTime = DWORD(uint64_t(ticks) >> 32);
        return time;
    };
    FILETIME access;
    FILETIME write;
    if (now) {
        GetSystemTimeAsFileTime(&access);
        write = access;
    } else {
        access = file_time(atime_ns);
        write  = file_time(mtime_ns);
    }
    BOOL  done  = SetFileTime(handle, nullptr, &access, &write);
    DWORD error = done ? 0 : GetLastError();
    CloseHandle(handle);
    return done ? 0 : errno_of(error);
}

// X_OK has no meaning for the CRT (it rejects the mode): existence, read and write are checked
// X_OK is "can run" like on POSIX: the CRT sets _S_IEXEC for a directory and the extensions that
// run (.exe .com .bat .cmd), _waccess only knows read and write
int access(std::string const& path, int mode, bool& ok) {
    std::wstring name = wide(path);
    ok                = ::_waccess(name.c_str(), mode & 06) == 0;
    if (ok && (mode & 01)) {
        struct _stat64 st;
        ok = ::_wstat64(name.c_str(), &st) == 0 && (st.st_mode & _S_IEXEC) != 0;
    }
    return 0;
}

bool is_directory(uint32_t mode) { return (mode & _S_IFMT) == _S_IFDIR; }
bool is_regular(uint32_t mode) { return (mode & _S_IFMT) == _S_IFREG; }
// a link only comes from stat(path, out, false): _stat64 reports the target
bool is_symlink(uint32_t mode) { return (mode & 0xF000) == mode_symlink; }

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
