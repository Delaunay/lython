# the sys module: sys.modules and sys.path are the ones of the importer
import sys

print(type(sys), sys.__name__, sys.modules["sys"] is sys)
print(type(sys.modules), "__main__" in sys.modules, sys.modules["__main__"].__name__)
print(sys.modules["__main__"] is __import__("__main__"))
print(type(sys.path), all(isinstance(p, str) for p in sys.path))
print(type(sys.argv), len(sys.argv) >= 1, isinstance(sys.argv[0], str))

# numbers and versions (their values depend on the interpreter)
print(sys.maxsize == 2**63 - 1, sys.maxunicode == 0x10FFFF)
print(sys.byteorder in ("little", "big"), isinstance(sys.platform, str))
print(isinstance(sys.version, str), isinstance(sys.hexversion, int))
print(sys.version_info >= (3, 8), sys.version_info[:2] == (3, 12), len(sys.version_info))
print(sys.version_info.major, sys.version_info.minor, sys.version_info.releaselevel)
print(type(sys.version_info).__name__, isinstance(sys.version_info, tuple))
major, minor, *rest = sys.version_info
print(major, minor, len(rest))
print(isinstance(sys.implementation.name, str), sys.implementation.version == sys.version_info)
print(sys.getdefaultencoding(), sys.getfilesystemencoding())

# sys.intern
a = sys.intern("".join(["ab", "cd"]))
print(a, a is sys.intern("abcd"))
try:
    sys.intern(1)
except TypeError as e:
    print(e)

# the recursion limit
print(sys.getrecursionlimit())
sys.setrecursionlimit(60)
print(sys.getrecursionlimit())


def recurse(n):
    return recurse(n + 1)


try:
    recurse(0)
except RecursionError as e:
    print("RecursionError", e)
sys.setrecursionlimit(1000)
for bad in (0, -5):
    try:
        sys.setrecursionlimit(bad)
    except ValueError as e:
        print(e)
try:
    sys.setrecursionlimit(1.5)
except TypeError as e:
    print(e)


def nested(n):
    if n == 0:
        try:
            sys.setrecursionlimit(3)
        except RecursionError as e:
            print("RecursionError", str(e).split(" at ")[0])
        return
    nested(n - 1)


nested(10)

# sys.stdout / sys.stderr
n = sys.stdout.write("written\n")
print(n, sys.stdout.write("é\n"))
sys.stdout.flush()
print(repr(sys.stdout), repr(sys.stderr))
print(sys.stdout.fileno(), sys.stderr.fileno(), sys.stdout.writable(), sys.stdout.readable())
print(sys.__stdout__ is sys.stdout, sys.__stderr__ is sys.stderr, type(sys.stdout).__name__)
try:
    sys.stdout.write(3)
except TypeError as e:
    print(e)

# types.SimpleNamespace (sys.implementation is one)
import types

ns = types.SimpleNamespace(a=1, b="x")
print(ns, ns.a, ns == types.SimpleNamespace(a=1, b="x"), ns == types.SimpleNamespace(a=1))
ns.c = [ns]
print(ns)
try:
    types.SimpleNamespace(1)
except TypeError as e:
    print(e)

# sys.exit raises SystemExit
for args in [(), (3,), ("message",), (None,)]:
    try:
        sys.exit(*args)
    except SystemExit as e:
        print("SystemExit", repr(e), e.code, e.args)
print(SystemExit(1, 2).code, issubclass(SystemExit, BaseException), issubclass(SystemExit, Exception))
try:
    try:
        sys.exit(2)
    finally:
        print("finally runs")
except SystemExit as e:
    print("caught", e.code)
