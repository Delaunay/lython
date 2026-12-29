#pragma once

//
// Files: what the os and io modules of python do with the host, without an interpreter
//
//  * the file descriptors: open / read / write / lseek / close / ftruncate / fstat / isatty
//  * the file system: stat, listdir, getcwd, mkdir, rmdir, unlink, rename
//  * the environment variables of the process
//  * the errno values: their names (python's errno module) and messages (os.strerror)
//
// Every operation returns 0 or the errno of its failure (EINTR is retried), the callers decide
// what an error is (the VM raises python's OSError subclasses, rvm/os.cpp). POSIX only: the
// WebAssembly build uses the file system of emscripten (NODERAWFS: the disk of node).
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
bool isatty(int fd);

// File system
// -----------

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

// Environment
// -----------

// the variables of the process, in the order of environ
std::vector<std::pair<std::string, std::string>> environment();
int setenv(std::string const& name, std::string const& value);
int unsetenv(std::string const& name);

// Constants
// ---------

struct Constant {
    const char* name;
    int         value;
};

// the O_* flags of open() the host defines (O_RDONLY, O_CREAT, ...)
std::vector<Constant> const& open_flags();
// the errno names of the host (ENOENT, EACCES, ...): python's errno module
std::vector<Constant> const& errno_names();
// the message of an errno value (os.strerror)
std::string strerror(int err);

}  // namespace files
}  // namespace lython
