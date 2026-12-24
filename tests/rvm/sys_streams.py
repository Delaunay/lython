# sys.stdin / sys.stdout / sys.stderr, sys.flags, sys.float_info, sys.int_info, sys.getsizeof
import io
import sys

# the standard streams
print(repr(sys.stdin), repr(sys.stdout), repr(sys.stderr))
print(sys.stdin.fileno(), sys.stdout.fileno(), sys.stderr.fileno())
print(sys.stdin.readable(), sys.stdin.writable(), sys.stdout.readable(), sys.stdout.writable())
print(sys.stdin.name, sys.stdin.mode, sys.stdin.encoding, sys.stdout.encoding, sys.stdout.errors,
      sys.stderr.errors)
print(sys.__stdin__ is sys.stdin, type(sys.stdin).__name__, type(sys.stdin).__module__)
print(sys.stdin.closed, sys.stdout.closed)
try:
    sys.stdin.write("x")
except OSError as e:
    print("OSError", e)

# the bytes of sys.stdout.buffer
sys.stdout.flush()
n = sys.stdout.buffer.write(b"bytes\n")
sys.stdout.buffer.write(bytearray(b"bytearray\n"))
sys.stdout.buffer.flush()
print(n, type(sys.stdout.buffer).__name__)
try:
    sys.stdout.buffer.write("str")
except TypeError as e:
    print(e)
sys.stdout.writelines(["a", "b\n"])

# print writes to a replaced sys.stdout
saved = sys.stdout
capture = io.StringIO()
sys.stdout = capture
print("captured", 1, 2, sep="-")
print("second")
sys.stdout = saved
print(repr(capture.getvalue()))


class Writer:
    def __init__(self):
        self.parts = []

    def write(self, text):
        self.parts.append(text)
        return len(text)

    def flush(self):
        self.parts.append("<flush>")


w = Writer()
sys.stdout = w
print("a", "b", flush=True)
sys.stdout = sys.__stdout__
print(w.parts)

# print(file=sys.stderr) goes to sys.stderr, a replaced one too
err = io.StringIO()
sys.stderr = err
print("to stderr", file=sys.stderr)
sys.stderr = sys.__stderr__
print(repr(err.getvalue()))

# None: print writes nothing
sys.stdout = None
print("lost")
sys.stdout = sys.__stdout__

# input() reads a replaced sys.stdin, writes the prompt to sys.stdout
sys.stdin = io.StringIO("first line\nsecond\nno newline")
print(repr(input()), repr(input("prompt> ")), repr(input()))
try:
    input()
except EOFError as e:
    print("EOFError", e)
sys.stdin = sys.__stdin__

# sys.flags / sys.float_info / sys.int_info
print(type(sys.flags).__name__, isinstance(sys.flags, tuple), len(sys.flags))
print(sys.flags.debug, sys.flags.optimize, sys.flags.verbose, sys.flags.interactive,
      sys.flags.dev_mode, sys.flags.isolated, sys.flags.quiet, sys.flags.inspect)
print(sys.flags[0], sys.flags[3])
print(sys.float_info)
print(sys.float_info.max, sys.float_info.epsilon, sys.float_info.dig, sys.float_info.mant_dig)
print(sys.float_info[0] == sys.float_info.max, len(sys.float_info))
print(sys.int_info.bits_per_digit, sys.int_info.sizeof_digit, len(sys.int_info))
print(sys.float_repr_style)
try:
    type(sys.flags)()
except TypeError as e:
    print("TypeError")
try:
    sys.flags.debug = 1
except AttributeError:
    print("AttributeError")

# sys.executable, sys.warnoptions
print(isinstance(sys.executable, str), sys.warnoptions, sys._xoptions)

# sys.getsizeof (the sizes depend on the interpreter)
print(isinstance(sys.getsizeof(1), int), sys.getsizeof([]) > 0)
print(sys.getsizeof([1, 2, 3]) > sys.getsizeof([]), sys.getsizeof("abcdef") > sys.getsizeof(""))


class Sized:
    def __sizeof__(self):
        return 100


print(sys.getsizeof(Sized()) >= 100)


class Bad:
    def __sizeof__(self):
        return -1


try:
    sys.getsizeof(Bad())
except ValueError as e:
    print(e)


class NoSize:
    def __sizeof__(self):
        raise TypeError("no")


print(sys.getsizeof(NoSize(), 42))
