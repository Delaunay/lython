# PEP 646: def f(*args: *Ts), the annotation is the one element the value unpacks to
import typing

log = []


def note(name, value):
    log.append(name)
    return value


def f[*Ts](*args: *Ts) -> tuple[*Ts]:
    return args


print(f(1, "a"), repr(f.__annotations__["args"]))


def g(*args: *tuple[int, str]):
    first, second = args
    return first + 1, second.upper()


print(g(1, "a"), g.__annotations__)


def h(a: note("a", int), *args: *note("args", (str,)), k: note("k", 1) = 2, **kw: note("kw", 3)) -> note("return", 4):
    return a, args, k, kw


print(h(1, 2, k=3, z=4), h.__annotations__, log)


class C[*Ts]:
    def method(self, *args: *Ts):
        return args


print(C().method(1, 2), C.method.__annotations__)

try:
    def bad(*args: *note("two", (int, str))):
        pass
except ValueError as e:
    print("ValueError", e)
try:
    def bad(*args: *note("int", 1)):
        pass
except TypeError:
    print("TypeError")
