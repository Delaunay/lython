# os and os.path: the pure path functions, the environment, the file system (in a temporary
# directory: nothing machine specific is printed)
import os
import os.path
import errno
import stat
import sys

# the separator of the lists of paths (PATH): ';' on Windows, where ':' follows a drive
print(os.name, os.sep, repr(os.linesep), os.curdir, os.pardir, os.extsep, os.altsep, os.pathsep == (';' if sys.platform == 'win32' else ':'), os.devnull)
print(os.path is sys.modules['os.path'], os.path.__name__, os.SEEK_SET, os.SEEK_CUR, os.SEEK_END)

# pure path functions
p = os.path
print(p.join('a', 'b', 'c.txt'), p.join('/a', '/b'), p.join('a/', 'b'), p.join('', 'x'), p.join('a', ''))
print(p.split('/a/b/c.txt'), p.split('c.txt'), p.split('/'), p.split('a/b/'))
print(p.splitext('a/b.tar.gz'), p.splitext('.bashrc'), p.splitext('a.b/c'), p.splitext('noext'))
print(p.basename('/a/b/c.txt'), p.basename('a/b/'), p.dirname('/a/b/c.txt'), p.dirname('c'))
print(p.normpath('a//b/./c/../d'), p.normpath('/../a'), p.normpath(''), p.normpath('//a'), p.normpath('a/b/..'))
print(p.isabs('/a'), p.isabs('a'), p.abspath('/a/./b/../c'), p.splitdrive('/a/b'), p.normcase('A/B'))
print(p.commonprefix(['/usr/lib', '/usr/local']), p.commonpath(['/usr/lib', '/usr/local']))
print(p.relpath('/a/b/c', '/a'), p.relpath('/a', '/a/b/c'), p.relpath('/x/y', '/x/y'))
print(p.join(b'a', b'b'), p.splitext(b'f.py'), p.basename(b'/x/y'))
print(p.abspath('.') == os.getcwd(), p.abspath('x') == p.join(os.getcwd(), 'x'))
for bad in (lambda: p.join('a', 1), lambda: p.join(b'a', 'b'), lambda: p.basename(3)):
    try:
        bad()
    except TypeError as e:
        print('TypeError', e)

# fspath and PathLike
class MyPath:
    def __init__(self, path): self.path = path
    def __fspath__(self): return self.path
print(os.fspath('x'), os.fspath(b'y'), os.fspath(MyPath('z')), p.join(MyPath('a'), 'b'))
print(isinstance(MyPath('a'), os.PathLike), issubclass(str, os.PathLike))
try:
    os.fspath(1)
except TypeError as e:
    print('TypeError', e)

# the environment
os.environ['LYTHON_OS_TEST'] = 'value'
print(os.environ['LYTHON_OS_TEST'], os.getenv('LYTHON_OS_TEST'), 'LYTHON_OS_TEST' in os.environ)
print(os.getenv('LYTHON_OS_TEST_MISSING'), os.getenv('LYTHON_OS_TEST_MISSING', 'default'))
print(os.environ.get('LYTHON_OS_TEST'), os.environ.setdefault('LYTHON_OS_TEST2', 'x'), os.environ.pop('LYTHON_OS_TEST2'))
del os.environ['LYTHON_OS_TEST']
print('LYTHON_OS_TEST' in os.environ, type(os.environ).__name__, isinstance(os.environ.copy(), dict))
try:
    os.environ['LYTHON_OS_TEST']
except KeyError as e:
    print('KeyError', e)
try:
    os.environ['X'] = 1
except TypeError as e:
    print('TypeError', e)
os.environ['HOME'] = '/home/someone'
print(p.expanduser('~/data'), p.expanduser('~'), p.expanduser('x/~'))
print(isinstance(os.get_exec_path(), list))

# errno and the errors
# (the errno values of the system are not printed: they differ, WebAssembly's are WASI's)
print(errno.errorcode[errno.ENOENT], os.strerror(errno.ENOENT), errno.errorcode[errno.EEXIST], errno.EACCES != errno.EEXIST)
e = OSError(errno.ENOENT, 'No such file or directory', 'missing.txt')
print(type(e).__name__, str(e).replace(str(errno.ENOENT), 'ENOENT'), e.args == (errno.ENOENT, e.strerror), e.errno == errno.ENOENT, e.strerror, e.filename, e.filename2)
print(str(OSError(errno.EEXIST, 'exists')).replace(str(errno.EEXIST), 'EEXIST'), type(OSError(errno.EISDIR, 'x')).__name__, OSError('plain'), OSError())
print(OSError(1, 'a', 'b', None, 'c'), IOError is OSError, EnvironmentError is OSError)
print(issubclass(FileNotFoundError, OSError), issubclass(BrokenPipeError, ConnectionError), os.error is OSError)
for code in ('EAGAIN', 'ECHILD', 'EPIPE', 'ECONNABORTED', 'ECONNREFUSED', 'ECONNRESET', 'EEXIST', 'ENOENT',
             'EISDIR', 'ENOTDIR', 'EINTR', 'EACCES', 'EPERM', 'ESRCH', 'ETIMEDOUT', 'EINVAL'):
    print(code, type(OSError(getattr(errno, code), 'x')).__name__)

# the file system, in a temporary directory
base = p.join(os.environ.get('TMPDIR', '/tmp'), 'lython_os_test_' + os.urandom(6).hex())
os.makedirs(p.join(base, 'sub', 'deeper'))
os.makedirs(p.join(base, 'sub'), exist_ok=True)
try:
    os.makedirs(p.join(base, 'sub'))
except FileExistsError as e:
    print('FileExistsError', e.errno == errno.EEXIST, e.filename == p.join(base, 'sub'), e.strerror)

name = p.join(base, 'file.txt')
fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
print(os.write(fd, b'hello\nworld\n'), os.write(fd, bytearray(b'!')))
os.close(fd)
fd = os.open(name, os.O_RDONLY)
print(os.read(fd, 5), os.lseek(fd, 0, os.SEEK_CUR), os.read(fd, 100), os.read(fd, 10))
print(os.lseek(fd, -3, os.SEEK_END), os.read(fd, 10), os.lseek(fd, 0, os.SEEK_SET), os.isatty(fd))
info = os.fstat(fd)
os.close(fd)
st = os.stat(name)
print(st.st_size, info.st_size, stat.S_ISREG(st.st_mode), stat.S_ISDIR(st.st_mode), len(st), st[6], type(st).__name__)
print(abs(st.st_mtime - st.st_mtime_ns / 1e9) < 1e-3, isinstance(st.st_mtime, float), isinstance(st.st_mtime_ns, int))
print(stat.S_ISDIR(os.stat(base).st_mode), stat.filemode(os.stat(base).st_mode)[0], stat.filemode(st.st_mode)[0])
print(p.exists(name), p.isfile(name), p.isdir(name), p.isdir(base), p.getsize(name), p.islink(name), p.lexists(name))
print(p.exists(p.join(base, 'nope')), p.isfile(p.join(base, 'nope')), p.samefile(name, p.join(base, 'sub', '..', 'file.txt')))

fd = os.open(p.join(base, 'sub', 'b.txt'), os.O_WRONLY | os.O_CREAT)
os.write(fd, b'b')
os.close(fd)
print(sorted(os.listdir(base)), sorted(os.listdir(p.join(base, 'sub'))), os.listdir(p.join(base, 'sub', 'deeper')))
print(sorted(os.listdir(os.fsencode(base))))
with os.scandir(base) as entries:
    for entry in sorted(entries, key=lambda e: e.name):
        print(entry.name, entry.is_dir(), entry.is_file(), entry.is_symlink(), entry.path == p.join(base, entry.name), repr(entry))
for root, dirs, files in os.walk(base):
    print(p.relpath(root, base), sorted(dirs), sorted(files))
for root, dirs, files in os.walk(base, topdown=False):
    print(p.relpath(root, base), sorted(dirs), sorted(files))

os.rename(name, p.join(base, 'renamed.txt'))
os.replace(p.join(base, 'renamed.txt'), p.join(base, 'sub', 'moved.txt'))
print(sorted(os.listdir(base)), sorted(os.listdir(p.join(base, 'sub'))))
os.truncate(p.join(base, 'sub', 'moved.txt'), 4)
print(p.getsize(p.join(base, 'sub', 'moved.txt')))

errors = [
    lambda: os.stat(p.join(base, 'missing')),
    lambda: os.listdir(p.join(base, 'sub', 'b.txt')),
    lambda: os.mkdir(p.join(base, 'sub')),
    lambda: os.rmdir(p.join(base, 'sub')),
    lambda: os.remove(p.join(base, 'missing')),
    lambda: os.open(p.join(base, 'missing'), os.O_RDONLY),
    lambda: os.open(p.join(base, 'sub'), os.O_WRONLY),
    lambda: os.rename(p.join(base, 'missing'), p.join(base, 'other')),
    lambda: os.read(-1, 1),
]
for fn in errors:
    try:
        fn()
    except OSError as e:
        print(type(e).__name__, errno.errorcode[e.errno], e.strerror,
              e.filename is None or e.filename.startswith(base), e.filename2 is None or e.filename2.startswith(base))

os.remove(p.join(base, 'sub', 'b.txt'))
os.unlink(p.join(base, 'sub', 'moved.txt'))
os.removedirs(p.join(base, 'sub', 'deeper'))
print(p.exists(base))

# the program's own directory
here = p.dirname(p.abspath(__file__))
print(p.basename(__file__), 'os_module.py' in os.listdir(here), p.isfile(p.join(here, 'os_module.out')))
print(p.splitext(p.basename(__file__)), p.basename(here))
