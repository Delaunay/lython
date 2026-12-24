//
// os: python code compiled when the module is first imported (frozen.h), CPython's Lib/os.py
// (3.12) for the posix platform on the native _os (rvm/os.cpp, src/files), without docstrings.
// The capabilities of the VM gate the access to the host (see rvm/os.cpp): without Environment,
// os.environ is an empty mapping whose changes stay in the VM. Differences: stat_result is a
// python tuple subclass (python: a structseq), scandir / DirEntry are python code on listdir and
// lstat, no dir_fd / fd arguments, no fwalk, chdir, chmod, symlink, link, utime, access, umask,
// process functions (fork, exec*, spawn*, system, popen, kill, ...), no bytes environ
// (environb), fsencode / fsdecode use utf-8 strict (no surrogateescape).
//

#include "rvm/frozen.h"

namespace lython {
namespace rvm {

char const* const frozen_os = R"PY(
import abc
import sys
import stat as st
from _collections_abc import _check_methods, MutableMapping, Mapping
GenericAlias = type(list[int])
import _os
from _os import *
from _os import environ as _environ_data, environ_access as _environ_access
from _random import urandom
__all__ = ['altsep', 'curdir', 'pardir', 'sep', 'pathsep', 'linesep', 'defpath', 'name', 'path', 'devnull', 'SEEK_SET', 'SEEK_CUR', 'SEEK_END', 'fsencode', 'fsdecode', 'get_exec_path', 'fdopen', 'extsep']
__all__.extend((n for n in dir(_os) if n[0] != '_' and n not in ('environ', 'environ_access')))
__all__.extend(('stat_result', 'scandir', 'DirEntry', 'urandom', 'getcwdb', 'error', 'PathLike', 'terminal_size', 'get_terminal_size'))
name = 'posix'
linesep = '\n'
error = OSError
import posixpath as path
sys.modules['os.path'] = path
from os.path import curdir, pardir, sep, pathsep, defpath, extsep, altsep, devnull
SEEK_SET = 0
SEEK_CUR = 1
SEEK_END = 2
F_OK = 0
R_OK = 4
W_OK = 2
X_OK = 1
supports_dir_fd = set()
supports_effective_ids = set()
supports_fd = set()
supports_follow_symlinks = set()

class stat_result(tuple):
    n_sequence_fields = 10
    n_fields = 16
    n_unnamed_fields = 3
    _fields = ('st_mode', 'st_ino', 'st_dev', 'st_nlink', 'st_uid', 'st_gid', 'st_size', 'st_atime', 'st_mtime', 'st_ctime')

    def __new__(cls, values, ns=None):
        values = tuple(values)
        if len(values) < 10:
            raise TypeError(f'os.stat_result() takes an at least 10-sequence ({len(values)}-sequence given)')
        self = tuple.__new__(cls, values[:10])
        self._ns = ns if ns is not None else tuple((int(t * 1000000000) for t in values[7:10]))
        return self

    @property
    def st_mode(self):
        return self[0]

    @property
    def st_ino(self):
        return self[1]

    @property
    def st_dev(self):
        return self[2]

    @property
    def st_nlink(self):
        return self[3]

    @property
    def st_uid(self):
        return self[4]

    @property
    def st_gid(self):
        return self[5]

    @property
    def st_size(self):
        return self[6]

    @property
    def st_atime(self):
        return self._ns[0] / 1000000000

    @property
    def st_mtime(self):
        return self._ns[1] / 1000000000

    @property
    def st_ctime(self):
        return self._ns[2] / 1000000000

    @property
    def st_atime_ns(self):
        return self._ns[0]

    @property
    def st_mtime_ns(self):
        return self._ns[1]

    @property
    def st_ctime_ns(self):
        return self._ns[2]

    def __repr__(self):
        fields = ', '.join((f'{name}={value!r}' for name, value in zip(self._fields, self)))
        return f'os.stat_result({fields})'

    def __reduce__(self):
        return (stat_result, (tuple(self),))
stat_result.__module__ = 'os'

def _stat_result(values):
    mode, ino, dev, nlink, uid, gid, size, atime_ns, mtime_ns, ctime_ns = values
    return stat_result((mode, ino, dev, nlink, uid, gid, size, atime_ns // 1000000000, mtime_ns // 1000000000, ctime_ns // 1000000000), (atime_ns, mtime_ns, ctime_ns))

def stat(path, *, dir_fd=None, follow_symlinks=True):
    if isinstance(path, int):
        return _stat_result(_os.fstat(path))
    return _stat_result(_os.stat(path, follow_symlinks=follow_symlinks))

def lstat(path, *, dir_fd=None):
    return _stat_result(_os.lstat(path))

def fstat(fd):
    return _stat_result(_os.fstat(fd))

def getcwdb():
    return getcwd().encode()

class terminal_size(tuple):
    n_fields = 2
    n_sequence_fields = 2
    __match_args__ = ('columns', 'lines')

    def __new__(cls, sequence):
        values = tuple(sequence)
        if len(values) != 2:
            raise TypeError(f'os.terminal_size() takes a 2-sequence ({len(values)}-sequence given)')
        return tuple.__new__(cls, values)

    @property
    def columns(self):
        return self[0]

    @property
    def lines(self):
        return self[1]

    def __repr__(self):
        return f'os.terminal_size(columns={self[0]!r}, lines={self[1]!r})'
terminal_size.__module__ = 'os'

def get_terminal_size(fd=1, /):
    return terminal_size(_os._get_terminal_size(fd))

def truncate(path, length):
    if isinstance(path, int):
        return ftruncate(path, length)
    fd = open(path, O_WRONLY)
    try:
        ftruncate(fd, length)
    finally:
        close(fd)

class DirEntry:
    __slots__ = ('name', 'path', '_stat', '_lstat')

    def __init__(self, directory, name):
        self.name = name
        self.path = path.join(directory, name)
        self._stat = None
        self._lstat = None

    def __fspath__(self):
        return self.path

    def __repr__(self):
        return f'<DirEntry {self.name!r}>'

    def stat(self, *, follow_symlinks=True):
        if not follow_symlinks:
            if self._lstat is None:
                self._lstat = lstat(self.path)
            return self._lstat
        if self._stat is None:
            if self.is_symlink():
                self._stat = stat(self.path)
            else:
                self._stat = self.stat(follow_symlinks=False)
        return self._stat

    def inode(self):
        return self.stat(follow_symlinks=False).st_ino

    def is_dir(self, *, follow_symlinks=True):
        try:
            return st.S_ISDIR(self.stat(follow_symlinks=follow_symlinks).st_mode)
        except FileNotFoundError:
            return False

    def is_file(self, *, follow_symlinks=True):
        try:
            return st.S_ISREG(self.stat(follow_symlinks=follow_symlinks).st_mode)
        except FileNotFoundError:
            return False

    def is_symlink(self):
        try:
            return st.S_ISLNK(self.stat(follow_symlinks=False).st_mode)
        except FileNotFoundError:
            return False

    def is_junction(self):
        return False
    __class_getitem__ = classmethod(GenericAlias)
DirEntry.__module__ = 'posix'

class _ScandirIterator:

    def __init__(self, directory, names):
        self._directory = directory
        self._names = iter(names)

    def __iter__(self):
        return self

    def __next__(self):
        return DirEntry(self._directory, next(self._names))

    def close(self):
        self._names = iter(())

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

def scandir(path='.'):
    path = fspath(path)
    return _ScandirIterator(path, listdir(path))

def makedirs(name, mode=511, exist_ok=False):
    head, tail = path.split(name)
    if not tail:
        head, tail = path.split(head)
    if head and tail and (not path.exists(head)):
        try:
            makedirs(head, exist_ok=exist_ok)
        except FileExistsError:
            pass
        cdir = curdir
        if isinstance(tail, bytes):
            cdir = bytes(curdir, 'ASCII')
        if tail == cdir:
            return
    try:
        mkdir(name, mode)
    except OSError:
        if not exist_ok or not path.isdir(name):
            raise

def removedirs(name):
    rmdir(name)
    head, tail = path.split(name)
    if not tail:
        head, tail = path.split(head)
    while head and tail:
        try:
            rmdir(head)
        except OSError:
            break
        head, tail = path.split(head)

def renames(old, new):
    head, tail = path.split(new)
    if head and tail and (not path.exists(head)):
        makedirs(head)
    rename(old, new)
    head, tail = path.split(old)
    if head and tail:
        try:
            removedirs(head)
        except OSError:
            pass
__all__.extend(['makedirs', 'removedirs', 'renames', 'truncate'])

def walk(top, topdown=True, onerror=None, followlinks=False):
    stack = [fspath(top)]
    islink, join = (path.islink, path.join)
    while stack:
        top = stack.pop()
        if isinstance(top, tuple):
            yield top
            continue
        dirs = []
        nondirs = []
        walk_dirs = []
        try:
            scandir_it = scandir(top)
        except OSError as error:
            if onerror is not None:
                onerror(error)
            continue
        cont = False
        with scandir_it:
            while True:
                try:
                    try:
                        entry = next(scandir_it)
                    except StopIteration:
                        break
                except OSError as error:
                    if onerror is not None:
                        onerror(error)
                    cont = True
                    break
                try:
                    is_dir = entry.is_dir()
                except OSError:
                    is_dir = False
                if is_dir:
                    dirs.append(entry.name)
                else:
                    nondirs.append(entry.name)
                if not topdown and is_dir:
                    if followlinks:
                        walk_into = True
                    else:
                        try:
                            is_symlink = entry.is_symlink()
                        except OSError:
                            is_symlink = False
                        walk_into = not is_symlink
                    if walk_into:
                        walk_dirs.append(entry.path)
        if cont:
            continue
        if topdown:
            yield (top, dirs, nondirs)
            for dirname in reversed(dirs):
                new_path = join(top, dirname)
                if followlinks or not islink(new_path):
                    stack.append(new_path)
        else:
            stack.append((top, dirs, nondirs))
            for new_path in reversed(walk_dirs):
                stack.append(new_path)
__all__.append('walk')

def get_exec_path(env=None):
    if env is None:
        env = environ
    try:
        path_list = env.get('PATH')
    except TypeError:
        path_list = None
    if path_list is None:
        path_list = defpath
    return path_list.split(pathsep)

class _Environ(MutableMapping):

    def __init__(self, data, encodekey, decodekey, encodevalue, decodevalue):
        self.encodekey = encodekey
        self.decodekey = decodekey
        self.encodevalue = encodevalue
        self.decodevalue = decodevalue
        self._data = data

    def __getitem__(self, key):
        try:
            value = self._data[self.encodekey(key)]
        except KeyError:
            raise KeyError(key) from None
        return self.decodevalue(value)

    def __setitem__(self, key, value):
        key = self.encodekey(key)
        value = self.encodevalue(value)
        _putenv(key, value)
        self._data[key] = value

    def __delitem__(self, key):
        encodedkey = self.encodekey(key)
        _unsetenv(encodedkey)
        try:
            del self._data[encodedkey]
        except KeyError:
            raise KeyError(key) from None

    def __iter__(self):
        keys = list(self._data)
        for key in keys:
            yield self.decodekey(key)

    def __len__(self):
        return len(self._data)

    def __repr__(self):
        formatted_items = ', '.join((f'{self.decodekey(key)!r}: {self.decodevalue(value)!r}' for key, value in self._data.items()))
        return f'environ({{{formatted_items}}})'

    def copy(self):
        return dict(self)

    def setdefault(self, key, value):
        if key not in self:
            self[key] = value
        return self[key]

    def __ior__(self, other):
        self.update(other)
        return self

    def __or__(self, other):
        if not isinstance(other, Mapping):
            return NotImplemented
        new = dict(self)
        new.update(other)
        return new

    def __ror__(self, other):
        if not isinstance(other, Mapping):
            return NotImplemented
        new = dict(other)
        new.update(self)
        return new

def _putenv(key, value):
    if _environ_access:
        putenv(key, value)

def _unsetenv(key):
    if _environ_access:
        unsetenv(key)

def _check_str(value):
    if not isinstance(value, str):
        raise TypeError('str expected, not %s' % type(value).__name__)
    return value
environ = _Environ(_environ_data, _check_str, str, _check_str, str)
del _environ_data

def getenv(key, default=None):
    return environ.get(key, default)
supports_bytes_environ = False
__all__.extend(('getenv', 'supports_bytes_environ'))

def fsencode(filename):
    filename = fspath(filename)
    if isinstance(filename, str):
        return filename.encode('utf-8')
    else:
        return filename

def fsdecode(filename):
    filename = fspath(filename)
    if isinstance(filename, bytes):
        return filename.decode('utf-8')
    else:
        return filename

def fdopen(fd, mode='r', buffering=-1, encoding=None, *args, **kwargs):
    if not isinstance(fd, int):
        raise TypeError('invalid fd type (%s, expected integer)' % type(fd))
    import io
    if 'b' not in mode:
        encoding = io.text_encoding(encoding)
    return io.open(fd, mode, buffering, encoding, *args, **kwargs)

class PathLike(abc.ABC):

    @abc.abstractmethod
    def __fspath__(self):
        raise NotImplementedError

    @classmethod
    def __subclasshook__(cls, subclass):
        if cls is PathLike:
            return _check_methods(subclass, '__fspath__')
        return NotImplemented
    __class_getitem__ = classmethod(GenericAlias)
)PY";

}  // namespace rvm
}  // namespace lython
