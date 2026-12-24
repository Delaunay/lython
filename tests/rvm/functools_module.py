import functools
from functools import partial, reduce, wraps, lru_cache, cache, cached_property
from functools import total_ordering, singledispatch, cmp_to_key, update_wrapper


# partial
def power(base, exp, *, mod=None):
    return base ** exp if mod is None else pow(base, exp, mod)


square = partial(power, exp=2)
print(square(5), square(5, exp=3))
cube_mod = partial(power, exp=3, mod=7)
print(cube_mod(4))
p = partial(int, base=2)
print(p("1010"), repr(p))
pp = partial(partial(max, 1), 5)
print(pp(3), pp.args, pp.keywords, pp.func is max, repr(pp))
print(repr(partial(divmod, 17)), partial(divmod, 17)(5))
try:
    partial(1)
except TypeError as e:
    print("TypeError:", e)
p.extra = "attr"
print(p.extra)


class Cell:
    def __init__(self):
        self.state = False

    def set_state(self, state):
        self.state = state

    set_alive = functools.partialmethod(set_state, True)


c = Cell()
c.set_alive()
print(c.state)

# reduce
print(reduce(lambda a, b: a + b, [1, 2, 3, 4]))
print(reduce(lambda a, b: a * b, range(1, 6), 10))
print(reduce(lambda a, b: a + b, [], "init"))
try:
    reduce(lambda a, b: a + b, [])
except TypeError as e:
    print("TypeError:", e)


# wraps / update_wrapper
def logged(func):
    @wraps(func)
    def inner(*args, **kwargs):
        print("calling", func.__name__)
        return func(*args, **kwargs)
    return inner


@logged
def add(a: int, b: int) -> int:
    "Add two numbers."
    return a + b


print(add(2, 3), add.__name__, add.__doc__, add.__qualname__, add.__wrapped__(1, 1))
print(add.__annotations__)


def plain():
    pass


plain.tag = "t"


def wrapper2():
    pass


update_wrapper(wrapper2, plain)
print(wrapper2.__name__, wrapper2.tag, wrapper2.__wrapped__ is plain)


# lru_cache
@lru_cache(maxsize=None)
def fib(n):
    return n if n < 2 else fib(n - 1) + fib(n - 2)


print(fib(80), fib.cache_info())
fib.cache_clear()
print(fib.cache_info())
info = fib.cache_info()
print(info.hits, info.maxsize, info[1], tuple(info), info._asdict())


@lru_cache(maxsize=2)
def sq(x):
    print("compute", x)
    return x * x


sq(1); sq(2); sq(1); sq(3); sq(2); sq(1)
print(sq.cache_info(), sq.cache_parameters())


@lru_cache
def ident(x):
    return x


print(ident(1), ident(1.0), ident.cache_info())


@lru_cache(typed=True)
def ident2(x):
    return x


print(ident2(1), ident2(1.0), ident2.cache_info())


@lru_cache
def kw(a, b=2):
    return a + b


print(kw(1), kw(1, b=3), kw(1, b=3), kw.cache_info())


@cache
def factorial(n):
    return n * factorial(n - 1) if n else 1


print(factorial(10), factorial(5), factorial.cache_info())


@lru_cache(maxsize=0)
def nocache(x):
    return x


print(nocache(1), nocache(1), nocache.cache_info())


# cached_property
class Data:
    def __init__(self, values):
        self.values = values
        self.calls = 0

    @cached_property
    def total(self):
        self.calls += 1
        return sum(self.values)


d = Data([1, 2, 3])
print(d.total, d.total, d.calls, "total" in d.__dict__)
del d.total
print(d.total, d.calls)
print(type(Data.total).__name__)


# total_ordering
@total_ordering
class Version:
    def __init__(self, major, minor):
        self.key = (major, minor)

    def __eq__(self, other):
        return self.key == other.key

    def __lt__(self, other):
        return self.key < other.key

    def __repr__(self):
        return "Version%r" % (self.key,)


a, b = Version(1, 2), Version(1, 10)
print(a < b, a <= b, a > b, a >= b, a == b, a != b)
print(sorted([Version(2, 0), Version(1, 5), Version(1, 0)]))
print(max(Version(2, 0), Version(3, 1)))
try:
    @total_ordering
    class Nothing:
        pass
except ValueError as e:
    print("ValueError:", e)


@total_ordering
class Gt:
    def __init__(self, v):
        self.v = v

    def __eq__(self, other):
        return self.v == other.v

    def __gt__(self, other):
        return self.v > other.v


print(Gt(1) < Gt(2), Gt(1) <= Gt(1), Gt(3) >= Gt(4))


# singledispatch
@singledispatch
def describe(obj):
    return "object " + repr(obj)


@describe.register
def _(obj: int):
    return "int " + str(obj)


@describe.register(list)
def _(obj):
    return "list of " + str(len(obj))


def describe_str(obj):
    return "str " + obj


describe.register(str, describe_str)


@describe.register
def _(obj: float | complex):
    return "number " + str(obj)


class MyList(list):
    pass


print(describe(1), describe(True), describe([1, 2]), describe(MyList([1])), describe("x"))
print(describe(2.5), describe(1j), describe(None), describe((1,)))
print(describe.dispatch(bool) is describe.dispatch(int), describe.registry[object].__name__)
print(describe.__name__)


class Formatter:
    @functools.singledispatchmethod
    def fmt(self, arg):
        return "default"

    @fmt.register
    def _(self, arg: int):
        return "int"

    @fmt.register
    def _(self, arg: str):
        return "str"


f = Formatter()
print(f.fmt(1), f.fmt("a"), f.fmt(None))


# cmp_to_key
def compare(a, b):
    return (a > b) - (a < b)


def by_len_then_reverse(a, b):
    if len(a) != len(b):
        return len(a) - len(b)
    return compare(b, a)


print(sorted(["bb", "a", "ccc", "aa", "c"], key=cmp_to_key(by_len_then_reverse)))
print(sorted([3, 1, 2], key=cmp_to_key(lambda a, b: b - a)))
K = cmp_to_key(compare)
print(K(1) < K(2), K(2) == K(2), K(3) >= K(4))
print(min([5, 3, 9], key=cmp_to_key(compare)))
print(functools.WRAPPER_ASSIGNMENTS, functools.WRAPPER_UPDATES)
