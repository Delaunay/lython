#pragma once

//
// Files: what the os and io modules of python do with the host, without an interpreter
//
//  * the file descriptors: open / read / write / lseek / close / ftruncate / fstat
//  * the file system: stat, listdir, getcwd, mkdir, rmdir, unlink, rename, links
//  * the errno values: their names (python's errno module) and messages (os.strerror)
//
// The paths lython gives out separate their parts with '/' on every system (Windows takes '/' as
// well as '\\'): generic_path
//
// Every operation returns 0 or the errno of its failure (EINTR is retried), the callers decide
// what an error is (the VM raises python's OSError subclasses, rvm/os.cpp).
//
//   files.cpp          the same everywhere: std::filesystem (listdir, getcwd, rename, links),
//                      read_file / write_all, the errno names
//   files_posix.cpp    the descriptors, stat, mkdir / rmdir / unlink, chmod / utime / access,
//                      the O_* flags (also WebAssembly: the file system of emscripten)
//   files_windows.cpp  the same with the CRT of MSVC (_wopen, _wstat64, ...)
//

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lython {
namespace files {

// os.stat_result: the times in nanoseconds since the epoch
struct Stat {
    uint32_t mode     = 0;
    uint64_t ino      = 0;
    uint64_t dev      = 0;
    uint64_t nlink    = 0;
    uint32_t uid      = 0;
    uint32_t gid      = 0;
    int64_t  size     = 0;
    int64_t  atime_ns = 0;
    int64_t  mtime_ns = 0;
    int64_t  ctime_ns = 0;
};

// File descriptors
// ----------------

// open(2): `flags` are the O_* values of the host (open_flags())
int  open(std::string const& path, int flags, int mode, int& fd);
// at most `size` bytes appended to `out` (none at the end of the file)
int  read(int fd, std::size_t size, std::string& out);
// one write(2): `written` may be less than data.size()
int  write(int fd, std::string_view data, std::size_t& written);
// every byte of `data`
int  write_all(int fd, std::string_view data);
int  lseek(int fd, int64_t offset, int whence, int64_t& position);
int  close(int fd);
int  ftruncate(int fd, int64_t size);
int  fstat(int fd, Stat& out);

// File system
// -----------

// `path` with '/' between its parts: '\\' becomes '/' on Windows, the same path elsewhere ('\\' is a
// character of a name on POSIX)
std::string generic_path(std::string const& path);

// lstat when !follow_symlinks
int stat(std::string const& path, Stat& out, bool follow_symlinks = true);
// the names of the entries of a directory, without . and .. (in the order of the system)
int listdir(std::string const& path, std::vector<std::string>& names);
int getcwd(std::string& out);
int mkdir(std::string const& path, int mode);
int rmdir(std::string const& path);
int unlink(std::string const& path);
// replaces `dst` when it exists (python's os.replace)
int rename(std::string const& src, std::string const& dst);

// the target of a symbolic link
int readlink(std::string const& path, std::string& out);
// chmod(2) / lchmod (fchmodat AT_SYMLINK_NOFOLLOW) when !follow_symlinks
int chmod(std::string const& path, int mode, bool follow_symlinks = true);
// utimensat(2): the times in nanoseconds, the current time when `now`
int utime(std::string const& path, int64_t atime_ns, int64_t mtime_ns, bool now,
          bool follow_symlinks = true);
// access(2): `ok` tells whether the access is granted (0 is returned for a refusal too)
int access(std::string const& path, int mode, bool& ok);
int symlink(std::string const& target, std::string const& link);
int link(std::string const& src, std::string const& dst);

// the whole content of a file
int read_file(std::string const& path, std::string& out);

// stat.S_ISDIR / S_ISREG / S_ISLNK of a Stat::mode
bool is_directory(uint32_t mode);
bool is_regular(uint32_t mode);
bool is_symlink(uint32_t mode);

// Constants
// ---------

struct Constant {
    const char* name;
    int         value;
};

// the O_* flags of open() the host defines (O_RDONLY, O_CREAT, ...)
std::vector<Constant> const& open_flags();
// O_RDONLY, O_WRONLY or O_RDWR: the access part of open() flags (flags & O_ACCMODE)
int access_mode(int flags);
// the errno names of the host (ENOENT, EACCES, ...): python's errno module
std::vector<Constant> const& errno_names();
// the message of an errno value (os.strerror)
std::string strerror(int err);

}  // namespace files
}  // namespace lython
