# open() and the io module: text and binary files (in a temporary directory), StringIO, BytesIO
import io
import os
import os.path

base = os.path.join(os.environ.get('TMPDIR', '/tmp'), 'lython_io_test_' + os.urandom(6).hex())
os.mkdir(base)
name = os.path.join(base, 'text.txt')

# writing and reading text
with open(name, 'w', encoding='utf-8') as f:
    print(type(f).__name__, type(f).__module__, f.mode, f.encoding, f.closed, f.writable(), f.readable())
    print(f.write('héllo\n'), f.write('wörld\n'), f.tell())
    f.writelines(['a\n', 'b\n'])
    print('x', 'y', file=f, sep=',')
print(f.closed, repr(f).startswith('<_io.TextIOWrapper'))
with open(name, encoding='utf-8') as f:
    print(repr(f.read()))
with open(name) as f:
    print(f.encoding, f.readline(), repr(f.readline()), f.readlines())
with open(name) as f:
    print([line for line in f], f.readline())
with open(name) as f:
    print(repr(f.read(3)), repr(f.read(4)), f.tell() > 0, repr(f.readline()))
    f.seek(0)
    print(repr(f.read(2)), f.seek(0, io.SEEK_END) > 0, repr(f.read()))
with open(name, 'a') as f:
    f.write('appended\n')
with open(name) as f:
    print(f.read().splitlines())
with open(name, 'r+') as f:
    f.write('H')
    f.seek(0)
    print(repr(f.readline()))
print(list(open(name)), open(name).read().count('\n'))

# newlines
with open(name, 'w', newline='') as f:
    f.write('unix\nwindows\r\nmac\rend')
with open(name, 'rb') as f:
    print(f.read())
with open(name) as f:
    print(repr(f.read()), f.newlines)
with open(name, newline='') as f:
    print(f.readlines())
with open(name, newline='\r\n') as f:
    print(f.readlines())
with open(name, 'w', newline='\r\n') as f:
    f.write('a\nb\n')
with open(name, 'rb') as f:
    print(f.read())

# binary files
data = bytes(range(256)) * 4
with open(os.path.join(base, 'data.bin'), 'wb') as f:
    print(type(f).__name__, f.mode, f.write(data), f.write(bytearray(b'tail')), f.tell())
with open(os.path.join(base, 'data.bin'), 'rb') as f:
    print(type(f).__name__, f.read(4), f.read1(2), f.peek(1)[:1], f.tell())
    print(f.seek(-4, 2), f.read(), f.read(), f.seek(10), f.read(3))
    buf = bytearray(5)
    print(f.readinto(buf), buf)
with open(os.path.join(base, 'data.bin'), 'rb') as f:
    print(len(f.read()) == len(data) + 4, f.raw.name == os.path.join(base, 'data.bin'), f.raw.mode)
with open(os.path.join(base, 'data.bin'), 'r+b') as f:
    print(type(f).__name__, f.read(2), f.write(b'XY'), f.seek(0), f.read(5))
    f.truncate(10)
print(os.path.getsize(os.path.join(base, 'data.bin')))
with open(os.path.join(base, 'data.bin'), 'rb', buffering=0) as f:
    print(type(f).__name__, f.read(3), f.readall())
with open(os.path.join(base, 'lines.bin'), 'wb') as f:
    f.write(b'one\ntwo\nthree')
with open(os.path.join(base, 'lines.bin'), 'rb') as f:
    print(f.readline(), list(f))

# exclusive creation, encodings, errors
with open(os.path.join(base, 'new.txt'), 'x') as f:
    f.write('created')
try:
    open(os.path.join(base, 'new.txt'), 'x')
except FileExistsError as e:
    print('FileExistsError', e.strerror)
with open(name, 'w', encoding='latin-1') as f:
    f.write('é')
with open(name, 'rb') as f:
    print(f.read())
with open(name, encoding='latin-1') as f:
    print(f.read())
try:
    with open(name, encoding='utf-8') as f:
        f.read()
except UnicodeDecodeError as e:
    print('UnicodeDecodeError', e.reason)
with open(name, encoding='utf-8', errors='replace') as f:
    print(repr(f.read()))
with open(name, 'w', encoding='utf-8') as f:
    f.write('€' * 3000 + '\n' + 'end')
with open(name, encoding='utf-8') as f:
    lines = f.readlines()
    print(len(lines), len(lines[0]), lines[1])

# errors
for args in [(os.path.join(base, 'missing.txt'),), (base, 'w'), (base,), (name, 'rw'), (name, 'rb', -1, 'utf-8'),
             (name, 'q'), (name, 'w', 0)]:
    try:
        open(*args)
        print('opened', args[1:])
    except (OSError, ValueError) as e:
        print(type(e).__name__, e if not isinstance(e, OSError) else e.strerror)
f = open(name)
f.close()
for fn in (f.read, f.readline, lambda: f.write('x'), lambda: f.seek(0), f.__enter__):
    try:
        fn()
    except ValueError as e:
        print('ValueError', e)
f.close()
with open(name, 'w') as f:
    try:
        f.read()
    except io.UnsupportedOperation as e:
        print('UnsupportedOperation', e, isinstance(e, OSError), isinstance(e, ValueError))
    try:
        f.write(b'bytes')
    except TypeError as e:
        print('TypeError', e)
with open(name, 'rb') as f:
    try:
        f.write(b'x')
    except io.UnsupportedOperation as e:
        print('UnsupportedOperation', e)
try:
    open(name, 'wb').write('text')
except TypeError as e:
    print('TypeError', e)

# a file object as an iterator, fileno, isatty, name, closefd
with open(name, 'w') as f:
    f.write('1\n2\n3\n')
f = open(name)
print(next(f), next(f), f.fileno() >= 0, f.isatty(), f.name == name, f.buffer.name == name)
f.close()
fd = os.open(name, os.O_RDONLY)
with open(fd, closefd=True) as f:
    print(f.read().split(), f.name == fd)

# StringIO
s = io.StringIO()
print(s.write('hello\n'), s.write('world'), s.tell(), repr(s.getvalue()))
s.seek(0)
print(repr(s.readline()), repr(s.read()), repr(s.read()), s.tell())
s.seek(2)
s.write('LL')
print(repr(s.getvalue()), s.tell(), s.truncate(4), repr(s.getvalue()), s.tell())
s.seek(8)
s.write('!')
print(repr(s.getvalue()))
s = io.StringIO('a\nb\nc')
print(s.readlines(), list(io.StringIO('x\ny\n')), io.StringIO('abc').read(2), s.closed)
s.close()
print(s.closed)
try:
    s.getvalue()
except ValueError as e:
    print('ValueError', e)
print(repr(io.StringIO('a\r\nb\rc\n', newline=None).getvalue()), io.StringIO('a\r\nb', newline=None).newlines)
print(io.StringIO('a\r\nb\rc\nd', newline='').readlines(), repr(io.StringIO('a\nb', newline='\r\n').getvalue()))
print(io.StringIO('a\r\nb\r\n', newline='\r\n').readlines())
with io.StringIO() as s:
    print('printed', 1, file=s)
    s.writelines(['x', 'y'])
    print(repr(s.getvalue()), s.readable(), s.writable(), s.seekable(), s.isatty(), s.encoding, s.errors)
for bad in (lambda: io.StringIO(1), lambda: io.StringIO('', newline='x'), lambda: io.StringIO().write(b'x'),
            lambda: io.StringIO().seek(-1), lambda: io.StringIO().seek(1, 1), lambda: io.StringIO().fileno()):
    try:
        bad()
    except (TypeError, ValueError, OSError) as e:
        print(type(e).__name__, e)
print(isinstance(io.StringIO(), io.TextIOBase), isinstance(io.StringIO(), io.IOBase), repr(io.StringIO()).startswith('<_io.StringIO object at'))

# BytesIO
b = io.BytesIO(b'0123456789')
print(b.read(3), b.tell(), b.seek(-2, 2), b.read(), b.getvalue(), b.getbuffer().nbytes)
b.seek(0)
print(b.write(b'ab'), b.getvalue(), b.readline(), b.seek(0, 2), b.write(b'\nnext'), b.getvalue().splitlines())
b = io.BytesIO()
print(b.write(b'x' * 5), b.truncate(2), b.getvalue(), b.read(), b.seek(10), b.write(b'!'), b.getvalue())
print(list(io.BytesIO(b'a\nb\n')), io.BytesIO(b'abc').read1(2), io.BytesIO().readable())
try:
    io.BytesIO().write('str')
except TypeError as e:
    print('TypeError', e)
wrapper = io.TextIOWrapper(io.BytesIO('é\nline2\n'.encode()), encoding='utf-8')
print(wrapper.readline(), wrapper.read(), wrapper.encoding)
out = io.BytesIO()
w = io.TextIOWrapper(out, encoding='utf-8', newline='\r\n')
w.write('a\nb')
w.flush()
print(out.getvalue())
print(io.SEEK_SET, io.SEEK_CUR, io.SEEK_END, io.DEFAULT_BUFFER_SIZE, io.open is open or io.open(name).read())
print(issubclass(io.FileIO, io.RawIOBase), issubclass(io.BufferedReader, io.BufferedIOBase), io.TextIOWrapper.__module__)

# the program's own source, relative to __file__
with open(__file__, encoding='utf-8') as f:
    print(f.readline().rstrip())
with open(os.path.join(os.path.dirname(__file__), 'io_module.py'), 'rb') as f:
    print(f.read(9))

for entry in os.listdir(base):
    os.remove(os.path.join(base, entry))
os.rmdir(base)
print(os.path.exists(base))
