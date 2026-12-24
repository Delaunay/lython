# annotations of classes, modules and functions
def trace(label, value):
    print("eval", label)
    return value


x: int = 3
y: str
(z): int = 5
(zz): trace("parenthesized", int)
print(x, z, __annotations__)
print("y" in globals())
if x > 0:
    w: trace("w", float) = trace("w value", 1.5)
print(__annotations__)


class A:
    "doc"
    t: int = 4
    u: str
    v = 1
    for i in range(2):
        k: bool = True


print(A.t, A.__annotations__)
print(list(A.__dict__)[:4])
print(hasattr(A, "u"))


class B(A):
    pass


print(B.__annotations__, "__annotations__" in B.__dict__)
print(B().__annotations__ is A.__annotations__)


class C:
    def m(self):
        pass


print(C.__annotations__, list(C.__dict__)[-1])


class Order:
    first: trace("ann", int) = trace("value", 1)


print(Order.__annotations__)


class Self:
    me: "Self"
    other: A


print(Self.__annotations__)
try:
    int.__annotations__
except AttributeError as e:
    print("AttributeError", e)
try:
    ValueError.__annotations__
except AttributeError as e:
    print("AttributeError", e)


def f(a: int, /, b: str = "b", *c: float, d: bool, e: A = None, **g: str) -> None:
    n: undefined_name = 1
    m: undefined_name
    return n


print(f.__annotations__)
print(f(1, d=True))


def g(a, b):
    pass


print(g.__annotations__)
g.__annotations__ = {"a": int}
print(g.__annotations__)
g.__annotations__ = None
print(g.__annotations__)
try:
    g.__annotations__ = 3
except TypeError as e:
    print("TypeError", e)


def deco(fn):
    print("deco", fn.__annotations__)
    return fn


@deco
def h(p: trace("p", int) = trace("default", 0)) -> trace("return", str):
    return str(p)


def outer():
    T = list

    def inner(x: T) -> T:
        return x

    class Local:
        attr: T

    return inner, Local


inner, Local = outer()
print(inner.__annotations__, Local.__annotations__)

lam = lambda q: q
print(lam.__annotations__)


class Nested:
    class Inner:
        a: int

    b: Inner
    try:
        c: int = 1
    except Exception:
        pass
    while False:
        d: int
    match 1:
        case 1:
            e: str


print(Nested.__annotations__, Nested.Inner.__annotations__)


class Manual:
    __annotations__ = {"manual": 1}
    m: int


print(Manual.__annotations__)


def no_value_in_function():
    local: int
    try:
        print(local)
    except UnboundLocalError:
        print("unbound")


no_value_in_function()


# generic aliases and unions are evaluated like any annotation
def typed(a: list[int], b: dict[str, int] | None = None, *c: tuple[int, ...]) -> int | str:
    return 0


print(typed.__annotations__)


class Fields:
    items: list[int] = []
    mapping: dict[str, list[int]] | None


print(Fields.__annotations__)
