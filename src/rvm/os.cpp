//
// _os: the native part of the os module (lib/os.py), python's posix module on the
// standalone functions of src/files (files.h)
//
// The capabilities of the VM (capabilities.h) gate the access to the host:
//
//  FileRead     getcwd, listdir, stat / lstat, readlink, open for reading, read
//  FileRead     access
//  FileWrite    mkdir, rmdir, unlink, rename, chmod, utime, symlink, link, open for writing
//               (O_WRONLY, O_RDWR, O_CREAT, O_TRUNC, O_APPEND), write, ftruncate
//  either       fstat, lseek, close (the descriptors opened by the VM are closed with it)
//  Input        read(0) (stdin)
//  Output       write(1) / write(2) (stdout, stderr)
//  Environment  environ is the variables of the process (an empty dict without it, which the
//               program may fill: os.environ then changes in the VM only), putenv / unsetenv,
//               getpid, cpu_count (None without it)
//
// A sandbox that scoped the disk (SandboxOptions::root, `lython rvm --root=<dir>`) scopes every
// path of these natives with it: check_path resolves the path against the root of the VM, follows
// the symbolic links of it and refuses the one that leaves the root with a PermissionError before
// the system call is made. Without a root the paths reach the host as they are.
//
// A missing capability is a PermissionError; the errors of the system are the OSError subclass
// of their errno (VM::raise_os_error) with python's messages.
//

#include "os/env.h"
#include "os/files.h"
#include "os/process.h"
#include "os/terminal.h"
#include "rvm/loader.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <set>
#include <thread>

namespace lython {
namespace rvm {

// the descriptors a VM opened and did not close: closed when the VM is destroyed (a program
// that does not close its files does not leak them in the host)
struct OpenFiles {
    std::set<int> fds;

    ~OpenFiles() {
        for (int fd: fds) {
            files::close(fd);
        }
    }
};

namespace {

void opened(VM& vm, int fd) {
    if (!vm.open_files) {
        vm.open_files = std::make_shared<OpenFiles>();
    }
    vm.open_files->fds.insert(fd);
}

void closed(VM& vm, int fd) {
    if (vm.open_files) {
        vm.open_files->fds.erase(fd);
    }
}

// the operations on a descriptor (fstat, lseek, close): FileRead or FileWrite
void require_file(VM& vm, const char* what) {
    if (!vm.allowed(Capability::FileWrite)) {
        vm.require(Capability::FileRead, what);
    }
}

TValue obj(GCObject* o) { return TValue::object(o); }

// a path argument: str, bytes or os.PathLike (python's path_converter); `is_bytes` tells to
// return bytes names
std::string path_arg(VM& vm, TValue value, const char* fn, const char* arg, bool& is_bytes) {
    TValue v = vm.plain(value);
    is_bytes = false;
    if (v.is<String>()) {
        return v.as<String>()->data;
    }
    if (v.is<Bytes>()) {
        is_bytes = true;
        return v.as<Bytes>()->data;
    }
    TValue fspath;
    if (vm.special(v, vm.intern("__fspath__"), fspath)) {
        Pin    pin(vm, {fspath});
        TValue path = vm.plain(vm.call(fspath, {}));
        if (path.is<String>()) {
            return path.as<String>()->data;
        }
        if (path.is<Bytes>()) {
            is_bytes = true;
            return path.as<Bytes>()->data;
        }
        vm.raise(vm.b.TypeError, "expected " + vm.type_name(v) + ".__fspath__() to return str or bytes, not " +
                                     vm.type_name(path));
    }
    vm.raise(vm.b.TypeError, std::string(fn) + ": " + arg + " should be string, bytes or os.PathLike, not " +
                                 vm.type_name(v));
}

std::string path_arg(VM& vm, TValue value, const char* fn, const char* arg = "path") {
    bool is_bytes = false;
    return path_arg(vm, value, fn, arg, is_bytes);
}

// the path of a native as the system takes it: files::generic_path, so a Windows spelling
// ('..\\..\\secret.txt') reaches the scope with '/' between its parts and is split into its
// components there instead of passing the check as one component (PathScope in loader.h). The
// identity on POSIX, where '\\' is a character of a name
std::string system_path(std::string const& path) {
    return files::generic_path(path);
}

// the path of a native, resolved against the root of the VM when the host scoped the disk
// (SandboxOptions::root, PathScope in loader.h): a path a symbolic link takes outside the root is
// a PermissionError (OSError(EACCES)) and the system call is not made. A link that stays inside
// the root is followed, so the path handed back is the one the system reaches with it.
// `filename` is the argument as the program gave it (the filename of the OSError). Without a root
// the path is returned as it is: the behaviour of a VM the host did not scope.
std::string check_path(VM& vm, std::string const& path, TValue filename = TValue::undef(),
                       TValue filename2 = TValue::undef()) {
    std::shared_ptr<PathScope> const& scope = vm.scope;
    if (scope == nullptr || !scope->enabled()) {
        return path;
    }
    std::string resolved;
    std::string outside;
    if (!scope->check(path, resolved, &outside)) {
        vm.raise_os_error(EACCES, filename.is_undef() ? vm.str(path) : filename,
                          outside.empty() ? TValue::undef()
                                          : (filename2.is_undef() ? vm.str(outside) : filename2));
    }
    return resolved;
}

int64_t int_arg(VM& vm, TValue value, const char* what) {
    TValue v = vm.plain(value);
    if (!v.is_integral()) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(v) + "' object cannot be interpreted as an integer");
    }
    return v.as_int();
}

void count(VM& vm, CallArgs const& args, const char* name, int min, int max) {
    if (args.npos < min || args.npos > max) {
        std::string expected = min == max ? "exactly " + std::to_string(min)
                               : args.npos < min ? "at least " + std::to_string(min)
                                                 : "at most " + std::to_string(max);
        vm.raise(vm.b.TypeError, std::string(name) + "() takes " + expected + " argument" +
                                     (max == 1 && min == max ? "" : "s") + " (" + std::to_string(args.npos) +
                                     " given)");
    }
}

// the filename of an OSError: the argument as given
[[noreturn]] void fail(VM& vm, int err, TValue filename = TValue::undef(), TValue filename2 = TValue::undef()) {
    vm.raise_os_error(err, filename, filename2);
}

bool follow_symlinks(VM& vm, CallArgs const& args) {
    TValue const* follow = args.keyword("follow_symlinks");
    return follow == nullptr || vm.truthy(*follow);
}

// (mode, ino, dev, nlink, uid, gid, size, atime_ns, mtime_ns, ctime_ns): os.stat_result is
// made in python
TValue stat_tuple(VM& vm, files::Stat const& st) {
    return obj(vm.new_tuple({
        TValue::integer(int64_t(st.mode)),
        TValue::integer(int64_t(st.ino)),
        TValue::integer(int64_t(st.dev)),
        TValue::integer(int64_t(st.nlink)),
        TValue::integer(int64_t(st.uid)),
        TValue::integer(int64_t(st.gid)),
        TValue::integer(st.size),
        TValue::integer(st.atime_ns),
        TValue::integer(st.mtime_ns),
        TValue::integer(st.ctime_ns),
    }));
}

TValue os_getcwd(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "getcwd", 0, 0);
    vm.require(Capability::FileRead, "os.getcwd()");
    // the root of the sandbox is the directory the program works in: the cwd of the process is
    // not part of what a sandbox may see
    if (vm.scope != nullptr && vm.scope->enabled()) {
        return vm.str(vm.scope->root);
    }
    std::string cwd;
    if (int err = files::getcwd(cwd)) {
        fail(vm, err);
    }
    return vm.str(cwd);
}

TValue os_listdir(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "listdir", 0, 1);
    TValue      given    = args.npos > 0 && !args[0].is_none() ? args[0] : vm.str(".");
    Pin         pin(vm, {given});
    bool        is_bytes = false;
    std::string path     = path_arg(vm, given, "listdir", "path", is_bytes);
    vm.require(Capability::FileRead, "os.listdir()");
    path = system_path(check_path(vm, path, given));
    std::vector<std::string> names;
    if (int err = files::listdir(path, names)) {
        fail(vm, err, given);
    }
    List* list = vm.new_list();
    pin.add(obj(list));
    for (std::string& name: names) {
        list->items.push_back(is_bytes ? vm.new_bytes(std::move(name)) : vm.str(name));
    }
    return obj(list);
}

TValue os_stat(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "stat", 1, 1);
    std::string path = path_arg(vm, args[0], "stat");
    vm.require(Capability::FileRead, "os.stat()");
    path = system_path(check_path(vm, path, args[0]));
    files::Stat st;
    if (int err = files::stat(path, st, follow_symlinks(vm, args))) {
        fail(vm, err, args[0]);
    }
    return stat_tuple(vm, st);
}

TValue os_lstat(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "lstat", 1, 1);
    std::string path = path_arg(vm, args[0], "lstat");
    vm.require(Capability::FileRead, "os.lstat()");
    // lstat acts on the link itself: its last component is not resolved
    path = system_path(check_path(vm, path, args[0]));
    files::Stat st;
    if (int err = files::stat(path, st, false)) {
        fail(vm, err, args[0]);
    }
    return stat_tuple(vm, st);
}

TValue os_fstat(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "fstat", 1, 1);
    int fd = int(int_arg(vm, args[0], "fd"));
    require_file(vm, "os.fstat()");
    files::Stat st;
    if (int err = files::fstat(fd, st)) {
        fail(vm, err);
    }
    return stat_tuple(vm, st);
}

TValue os_readlink(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "readlink", 1, 1);
    bool        is_bytes = false;
    std::string path     = path_arg(vm, args[0], "readlink", "path", is_bytes);
    vm.require(Capability::FileRead, "os.readlink()");
    // readlink reads the link itself: its last component is not resolved
    path = system_path(check_path(vm, path, args[0]));
    std::string target;
    if (int err = files::readlink(path, target)) {
        fail(vm, err, args[0]);
    }
    return is_bytes ? vm.new_bytes(std::move(target)) : vm.str(target);
}

// chmod(path, mode, *, follow_symlinks=True)
TValue os_chmod(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "chmod", 1, 2);
    std::string   path = path_arg(vm, args[0], "chmod");
    TValue const* kw   = args.keyword("mode");
    if (args.npos < 2 && kw == nullptr) {
        vm.raise(vm.b.TypeError, "chmod() missing required argument 'mode' (pos 2)");
    }
    int mode = int(int_arg(vm, args.npos > 1 ? args[1] : *kw, "mode"));
    vm.require(Capability::FileWrite, "os.chmod()");
    // chmod with follow_symlinks=False acts on the link itself: its last component is not resolved
    bool follows = follow_symlinks(vm, args);
    path         = system_path(check_path(vm, path, args[0]));
    if (int err = files::chmod(path, mode, follows)) {
        fail(vm, err, args[0]);
    }
    return TValue::none();
}

// seconds (int or float) as nanoseconds
int64_t seconds_ns(VM& vm, TValue value) {
    TValue v = vm.plain(value);
    if (v.is_integral()) {
        return v.as_int() * 1000000000;
    }
    if (v.is_float()) {
        return int64_t(std::floor(v.as_float() * 1e9));
    }
    vm.raise(vm.b.TypeError, "an integer or float is required, not " + vm.type_name(v));
}

// utime(path, times=None, *, ns=None, follow_symlinks=True)
TValue os_utime(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "utime", 1, 2);
    std::string   path  = path_arg(vm, args[0], "utime");
    TValue        times = args.npos > 1 ? args[1] : TValue::none();
    if (TValue const* kw = args.keyword("times")) {
        times = *kw;
    }
    TValue const* ns    = args.keyword("ns");
    bool          now   = true;
    int64_t       atime = 0;
    int64_t       mtime = 0;
    if (!times.is_none()) {
        if (ns != nullptr) {
            vm.raise(vm.b.ValueError, "utime: you may specify either 'times' or 'ns' but not both");
        }
        if (!times.is<Tuple>() || times.as<Tuple>()->items.size() != 2) {
            vm.raise(vm.b.TypeError, "utime: 'times' must be either a tuple of two ints or None");
        }
        atime = seconds_ns(vm, times.as<Tuple>()->items[0]);
        mtime = seconds_ns(vm, times.as<Tuple>()->items[1]);
        now   = false;
    } else if (ns != nullptr) {
        if (!ns->is<Tuple>() || ns->as<Tuple>()->items.size() != 2) {
            vm.raise(vm.b.TypeError, "utime: 'ns' must be a tuple of two ints");
        }
        atime = int_arg(vm, ns->as<Tuple>()->items[0], "ns");
        mtime = int_arg(vm, ns->as<Tuple>()->items[1], "ns");
        now   = false;
    }
    vm.require(Capability::FileWrite, "os.utime()");
    // utime with follow_symlinks=False acts on the link itself: its last component is not resolved
    bool follows = follow_symlinks(vm, args);
    path         = system_path(check_path(vm, path, args[0]));
    if (int err = files::utime(path, atime, mtime, now, follows)) {
        fail(vm, err, args[0]);
    }
    return TValue::none();
}

// access(path, mode): whether the process may access the file
TValue os_access(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "access", 2, 2);
    std::string path = path_arg(vm, args[0], "access");
    int         mode = int(int_arg(vm, args[1], "mode"));
    vm.require(Capability::FileRead, "os.access()");
    path = system_path(check_path(vm, path, args[0]));
    bool ok = false;
    files::access(path, mode, ok);
    return TValue::boolean(ok);
}

// symlink(src, dst, target_is_directory=False)
TValue os_symlink(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "symlink", 2, 3);
    std::string src = path_arg(vm, args[0], "symlink", "src");
    std::string dst = path_arg(vm, args[1], "symlink", "dst");
    vm.require(Capability::FileWrite, "os.symlink()");
    src = system_path(check_path(vm, src, args[0], args[1]));
    // the link the program makes is the link itself: its last component is not resolved
    dst = system_path(check_path(vm, dst, args[1], args[0]));
    if (int err = files::symlink(src, dst)) {
        fail(vm, err, args[0], args[1]);
    }
    return TValue::none();
}

TValue os_link(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "link", 2, 2);
    std::string src = path_arg(vm, args[0], "link", "src");
    std::string dst = path_arg(vm, args[1], "link", "dst");
    vm.require(Capability::FileWrite, "os.link()");
    src = system_path(check_path(vm, src, args[0], args[1]));
    // the new name is the entry itself: its last component is not resolved
    dst = system_path(check_path(vm, dst, args[1], args[0]));
    if (int err = files::link(src, dst)) {
        fail(vm, err, args[0], args[1]);
    }
    return TValue::none();
}

TValue os_mkdir(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "mkdir", 1, 2);
    std::string   path = path_arg(vm, args[0], "mkdir");
    TValue const* kw   = args.keyword("mode");
    int mode = args.npos > 1 ? int(int_arg(vm, args[1], "mode")) : kw != nullptr ? int(int_arg(vm, *kw, "mode")) : 0777;
    vm.require(Capability::FileWrite, "os.mkdir()");
    path = system_path(check_path(vm, path, args[0]));
    if (int err = files::mkdir(path, mode)) {
        fail(vm, err, args[0]);
    }
    return TValue::none();
}

TValue os_rmdir(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "rmdir", 1, 1);
    std::string path = path_arg(vm, args[0], "rmdir");
    vm.require(Capability::FileWrite, "os.rmdir()");
    // rmdir takes out the directory itself: its last component is not resolved
    path = system_path(check_path(vm, path, args[0]));
    if (int err = files::rmdir(path)) {
        fail(vm, err, args[0]);
    }
    return TValue::none();
}

TValue os_unlink(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "remove", 1, 1);
    std::string path = path_arg(vm, args[0], "remove");
    vm.require(Capability::FileWrite, "os.remove()");
    // remove takes out the entry itself: its last component is not resolved
    path = system_path(check_path(vm, path, args[0]));
    if (int err = files::unlink(path)) {
        fail(vm, err, args[0]);
    }
    return TValue::none();
}

TValue os_rename(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "rename", 2, 2);
    std::string src = path_arg(vm, args[0], "rename", "src");
    std::string dst = path_arg(vm, args[1], "rename", "dst");
    vm.require(Capability::FileWrite, "os.rename()");
    src = system_path(check_path(vm, src, args[0], args[1]));
    // rename moves the entry itself: neither of its last components is resolved
    dst = system_path(check_path(vm, dst, args[1], args[0]));
    if (int err = files::rename(src, dst)) {
        fail(vm, err, args[0], args[1]);
    }
    return TValue::none();
}

// open(path, flags, mode=0o777): the reading needs FileRead, the writing FileWrite
TValue os_open(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "open", 2, 3);
    std::string path  = path_arg(vm, args[0], "open");
    int         flags = int(int_arg(vm, args[1], "flags"));
    int         mode  = args.npos > 2 ? int(int_arg(vm, args[2], "mode")) : 0777;
    int         access = files::access_mode(flags);
    if (access == O_RDONLY || access == O_RDWR) {
        vm.require(Capability::FileRead, "opening a file for reading");
    }
    if (access != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND)) != 0) {
        vm.require(Capability::FileWrite, "opening a file for writing");
    }
    path = system_path(check_path(vm, path, args[0]));
    int fd = -1;
    if (int err = files::open(path, flags, mode, fd)) {
        fail(vm, err, args[0]);
    }
    opened(vm, fd);
    return TValue::integer(fd);
}

TValue os_read(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "read", 2, 2);
    int     fd   = int(int_arg(vm, args[0], "fd"));
    int64_t size = int_arg(vm, args[1], "length");
    if (size < 0) {
        vm.raise(vm.b.ValueError, "negative length");
    }
    if (fd == 0) {
        vm.require(Capability::Input, "reading the standard input");
    } else {
        vm.require(Capability::FileRead, "os.read()");
    }
    std::string data;
    if (int err = files::read(fd, std::size_t(size), data)) {
        fail(vm, err);
    }
    return vm.new_bytes(std::move(data));
}

TValue os_write(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "write", 2, 2);
    int                fd = int(int_arg(vm, args[0], "fd"));
    buffer::MemoryView view;
    if (!vm.get_buffer(args[1], view)) {
        vm.raise(vm.b.TypeError, "a bytes-like object is required, not '" + vm.type_name(args[1]) + "'");
    }
    if (fd == 1 || fd == 2) {
        vm.require(Capability::Output, "writing to the standard output");
    } else {
        vm.require(Capability::FileWrite, "os.write()");
    }
    std::string data    = view.tobytes();
    std::size_t written = 0;
    if (int err = files::write(fd, data, written)) {
        fail(vm, err);
    }
    return TValue::integer(int64_t(written));
}

TValue os_lseek(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "lseek", 3, 3);
    int     fd     = int(int_arg(vm, args[0], "fd"));
    int64_t offset = int_arg(vm, args[1], "position");
    int     whence = int(int_arg(vm, args[2], "whence"));
    require_file(vm, "os.lseek()");
    int64_t position = 0;
    if (int err = files::lseek(fd, offset, whence, position)) {
        fail(vm, err);
    }
    return TValue::integer(position);
}

TValue os_close(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "close", 1, 1);
    int fd = int(int_arg(vm, args[0], "fd"));
    require_file(vm, "os.close()");
    closed(vm, fd);
    if (int err = files::close(fd)) {
        fail(vm, err);
    }
    return TValue::none();
}

TValue os_ftruncate(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "ftruncate", 2, 2);
    int     fd   = int(int_arg(vm, args[0], "fd"));
    int64_t size = int_arg(vm, args[1], "length");
    vm.require(Capability::FileWrite, "os.ftruncate()");
    if (int err = files::ftruncate(fd, size)) {
        fail(vm, err);
    }
    return TValue::none();
}

TValue os_isatty(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "isatty", 1, 1);
    int fd = int(int_arg(vm, args[0], "fd"));
    // the terminals of the process: false without access to it
    bool allowed = fd == 0 ? vm.allowed(Capability::Input)
                   : (fd == 1 || fd == 2) ? vm.allowed(Capability::Output)
                                          : vm.allowed(Capability::FileRead);
    return TValue::boolean(allowed && os::isatty(fd));
}

TValue os_strerror(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "strerror", 1, 1);
    return vm.str(files::strerror(int(int_arg(vm, args[0], "code"))));
}

// os.fspath(path): str and bytes as is, the __fspath__ of the rest. The path is *not* checked
// against the root of a scoped VM: os.fspath never touches the disk, and the os.path functions of
// lib/posixpath.py go through it on every call, so refusing an outside path there would break
// os.path.join('/etc', 'x') and os.path.basename('/etc/passwd') (python returns them). The paths
// that reach the disk go through check_path: io.open checks the path it gets again when it opens
// the file (lib/io.py calls os.open)
TValue os_fspath(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "fspath", 1, 1);
    TValue v = args[0];
    if (v.is<String>() || v.is<Bytes>() || vm.isinstance(v, vm.b.str) || vm.isinstance(v, vm.b.bytes)) {
        return v;
    }
    TValue fspath;
    if (!vm.special(v, vm.intern("__fspath__"), fspath)) {
        vm.raise(vm.b.TypeError, "expected str, bytes or os.PathLike object, not " + vm.type_name(v));
    }
    Pin    pin(vm, {fspath});
    TValue path = vm.call(fspath, {});
    if (!(path.is<String>() || path.is<Bytes>() || vm.isinstance(path, vm.b.str) || vm.isinstance(path, vm.b.bytes))) {
        vm.raise(vm.b.TypeError, "expected " + vm.type_name(v) + ".__fspath__() to return str or bytes, not " +
                                     vm.type_name(path));
    }
    return path;
}

std::string str_arg(VM& vm, TValue value, const char* fn) {
    TValue v = vm.plain(value);
    if (!v.is<String>()) {
        vm.raise(vm.b.TypeError, std::string(fn) + "() argument must be str, not " + vm.type_name(v));
    }
    return v.as<String>()->data;
}

TValue os_putenv(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "putenv", 2, 2);
    std::string name  = str_arg(vm, args[0], "putenv");
    std::string value = str_arg(vm, args[1], "putenv");
    if (name.empty() || name.find('=') != std::string::npos) {
        vm.raise(vm.b.ValueError, "illegal environment variable name");
    }
    if (name.find('\0') != std::string::npos || value.find('\0') != std::string::npos) {
        vm.raise(vm.b.ValueError, "embedded null byte");
    }
    vm.require(Capability::Environment, "os.putenv()");
    if (int err = os::setenv(name, value)) {
        fail(vm, err);
    }
    return TValue::none();
}

TValue os_unsetenv(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "unsetenv", 1, 1);
    std::string name = str_arg(vm, args[0], "unsetenv");
    if (name.empty() || name.find('=') != std::string::npos) {
        vm.raise(vm.b.ValueError, "illegal environment variable name");
    }
    vm.require(Capability::Environment, "os.unsetenv()");
    if (int err = os::unsetenv(name)) {
        fail(vm, err);
    }
    return TValue::none();
}

TValue os_getpid(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "getpid", 0, 0);
    vm.require(Capability::Environment, "os.getpid()");
    return TValue::integer(os::pid());
}

// _get_terminal_size(fd): (columns, lines) of the terminal of fd
TValue os_get_terminal_size(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "get_terminal_size", 1, 1);
    int fd = int(int_arg(vm, args[0], "fd"));
    int columns = 0, lines = 0;
    if (int err = os::terminal_size(fd, columns, lines)) {
        fail(vm, err);
    }
    return obj(vm.new_tuple({TValue::integer(columns), TValue::integer(lines)}));
}

TValue os_cpu_count(VM& vm, TValue, CallArgs const& args) {
    count(vm, args, "cpu_count", 0, 0);
    unsigned n = std::thread::hardware_concurrency();
    if (!vm.allowed(Capability::Environment) || n == 0) {
        return TValue::none();
    }
    return TValue::integer(int64_t(n));
}

}  // namespace

TValue module_os_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_os");
    Pin     pin(vm, {TValue::object(mod)});
    Dict*   g   = mod->globals;
    auto    def = [&](const char* name, NativeFn fn, const char* keywords = nullptr) {
        vm.def(g, name, fn, keywords);
    };
    def("getcwd", os_getcwd);
    def("listdir", os_listdir);
    def("stat", os_stat, "follow_symlinks");
    def("lstat", os_lstat);
    def("fstat", os_fstat);
    def("readlink", os_readlink);
    def("mkdir", os_mkdir, "mode");
    def("chmod", os_chmod, "mode follow_symlinks");
    def("utime", os_utime, "times ns follow_symlinks");
    def("access", os_access);
    def("symlink", os_symlink, "target_is_directory");
    def("link", os_link);
    def("rmdir", os_rmdir);
    def("unlink", os_unlink);
    def("remove", os_unlink);
    def("rename", os_rename);
    def("replace", os_rename);
    def("open", os_open);
    def("read", os_read);
    def("write", os_write);
    def("lseek", os_lseek);
    def("close", os_close);
    def("ftruncate", os_ftruncate);
    def("isatty", os_isatty);
    def("strerror", os_strerror);
    def("fspath", os_fspath);
    def("putenv", os_putenv);
    def("unsetenv", os_unsetenv);
    def("getpid", os_getpid);
    def("cpu_count", os_cpu_count);
    def("_get_terminal_size", os_get_terminal_size);
    for (files::Constant const& flag: files::open_flags()) {
        g->table.set(vm.str(flag.name), TValue::integer(flag.value));
    }

    // the variables of the process with Environment, an empty dict without
    Dict* env = vm.new_dict();
    g->table.set(vm.str("environ"), obj(env));
    bool granted = vm.allowed(Capability::Environment);
    g->table.set(vm.str("environ_access"), TValue::boolean(granted));
    if (granted) {
        for (auto const& [name, value]: os::environment()) {
            TValue key = vm.str(name);
            Pin    keep(vm, {key});
            env->table.set(key, vm.str(value));
        }
    }
    return TValue::object(mod);
}

// errno: the errno names of the host and errorcode (value: name)
TValue module_errno(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("errno");
    Pin     pin(vm, {TValue::object(mod)});
    Dict*   errorcode = vm.new_dict();
    mod->globals->table.set(vm.str("errorcode"), obj(errorcode));
    for (files::Constant const& name: files::errno_names()) {
        TValue key = TValue::integer(name.value);
        mod->globals->table.set(vm.str(name.name), key);
        if (errorcode->table.find(key) == nullptr) {
            errorcode->table.set(key, vm.str(name.name));
        }
    }
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
