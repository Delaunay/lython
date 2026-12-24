# natives reject the keyword arguments they do not accept, a class without __init__
# (and without __new__) takes no arguments
import math


def check(label, fn):
    try:
        print(label, "->", fn())
    except TypeError as e:
        print(label, "TypeError:", e)


class A:
    pass


class C:
    def __init__(self, x):
        super().__init__(x)


class N:
    def __new__(cls, x):
        return x


class E(Exception):
    pass


class S(list):
    pass


class I(int):
    pass


class D(dict):
    pass


class Hook:
    def __init_subclass__(cls, **kw):
        print("init_subclass", sorted(kw.items()))


# rejected keywords
check("print", lambda: print(1, x=2))
check("len", lambda: len([], x=1))
check("int", lambda: int(x=1))
check("int str", lambda: int("1", x=1))
check("float", lambda: float(x=1))
check("str", lambda: str(x=1))
check("list", lambda: list(x=1))
check("tuple", lambda: tuple(x=1))
check("set", lambda: set(x=1))
check("bool", lambda: bool(x=1))
check("range", lambda: range(x=1))
check("complex", lambda: complex(x=1))
check("bytes", lambda: bytes(x=1))
check("property", lambda: property(x=1))
check("min", lambda: min([1], x=1))
check("sum", lambda: sum([1], x=1))
check("enumerate", lambda: enumerate([], x=1))
check("sorted", lambda: sorted([], x=1))
check("round", lambda: round(1, x=1))
check("map", lambda: map(x=1))
check("isinstance", lambda: isinstance(1, int, x=1))
check("type", lambda: type(1, x=1))
check("append", lambda: [].append(1, x=2))
check("list.append", lambda: list.append([], 1, x=2))
check("sort", lambda: [].sort(x=1))
check("dict.get", lambda: {}.get(1, x=1))
check("fromkeys", lambda: dict.fromkeys([], x=1))
check("split", lambda: "a".split(x=1))
check("join", lambda: "".join([], x=1))
check("encode", lambda: "a".encode(x=1))
check("decode", lambda: b"a".decode(x=1))
check("set.add", lambda: set().add(1, x=1))
check("math.floor", lambda: math.floor(1, x=1))
check("math.isclose", lambda: math.isclose(1, 1, x=1))
check("send", lambda: (i for i in []).send(1, x=1))
check("ValueError", lambda: ValueError(x=1))
check("E", lambda: E(x=1))
check("S", lambda: S(x=1))
check("I", lambda: I(x=1))

# classes without __init__
check("A()", lambda: type(A()).__name__)
check("A(1)", lambda: A(1))
check("A(x=1)", lambda: A(x=1))
check("object(1)", lambda: object(1))
check("C(1)", lambda: C(1))
check("N(1)", lambda: N(1))
check("A.__init__", lambda: A.__init__(A(), 1))
check("object.__init__", lambda: object.__init__(A(), 1))

# accepted keywords
print(1, 2, sep="-", end="!\n", flush=True)
print(int("ff", base=16), str(object=12), sorted([3, 1, 2], key=lambda v: -v, reverse=True))
print(min([], default=0), max([1, 3], key=lambda v: -v), sum([1, 2], start=10))
print(list(enumerate("ab", start=1)), round(1.256, ndigits=2))
print("a,b,c".split(sep=",", maxsplit=1), "a b".rsplit(sep=" ", maxsplit=1))
print("é".encode(encoding="utf-8"), b"\xc3\xa9".decode(encoding="utf-8"), b"a b".split(sep=b" "))
items = [3, 1, 2]
items.sort(key=lambda v: v, reverse=True)
print(items, dict(a=1), D(b=2), math.isclose(1.0, 1.05, rel_tol=0.1, abs_tol=0.0))
d = {}
d.update(c=3)
print(d, complex(real=1, imag=2), bytes(source="é", encoding="utf-8"), "{x}".format(x=4))
print(property(fget=len).fget is len)
T = type("T", (Hook,), {}, flag=True)
