class Single:
    _inst = None

    def __new__(cls, *args):
        print("new", cls.__name__, args)
        if cls._inst is None:
            cls._inst = super().__new__(cls)
        return cls._inst

    def __init__(self, x):
        print("init", x)
        self.x = x


a = Single(1)
b = Single(2)
print(a is b, a.x)


class P:
    def __new__(cls, v):
        inst = object.__new__(cls)
        inst.v = v
        return inst


p = P(3)
print(p.v, type(p).__name__)


class Q(P):
    def __init__(self, v):
        print("Q init", v, self.v)


q = Q(4)


class Other:
    def __new__(cls):
        return 42

    def __init__(self):
        print("never")


print(Other())


class Cache:
    cache = {}

    def __new__(cls, key):
        if key not in Cache.cache:
            inst = super(Cache, cls).__new__(cls)
            inst.key = key
            Cache.cache[key] = inst
        return Cache.cache[key]


print(Cache("a") is Cache("a"), Cache("a") is Cache("b"))

try:
    object.__new__(P, 1)
except TypeError as e:
    print(e)


class N:
    pass


try:
    object.__new__(N, 1)
except TypeError as e:
    print(e)


class I:
    def __init__(self, a):
        pass


print(type(object.__new__(I, 1)).__name__)


class NN:
    def __new__(cls, *a):
        return super().__new__(cls, *a)


try:
    NN(1)
except TypeError as e:
    print(e)


class NI:
    def __new__(cls, *a):
        return super().__new__(cls, *a)

    def __init__(self, *a):
        print("NI init", a)


try:
    NI(1, 2)
except TypeError as e:
    print(e)
try:
    object.__new__(1)
except TypeError as e:
    print(e)
try:
    object.__new__()
except TypeError as e:
    print(e)
try:
    object.__new__(int)
except TypeError as e:
    print(e)
print(type(object.__new__(object)).__name__)
print(Single.__new__ is Single.__dict__["__new__"])


class Sub(Single):
    pass


s = Sub(5)
print(type(s).__name__)
print(Sub.__new__(Sub) is s)


class E(Exception):
    def __new__(cls, *args):
        print("E new", args)
        return super().__new__(cls, *args)


try:
    raise E("boom")
except E as e:
    print(repr(e))


class Pos(int):
    def __new__(cls, v):
        return super().__new__(cls, abs(v))


p = Pos(-5)
print(p, type(p).__name__, p + 1, isinstance(p, int))


class Point(tuple):
    def __new__(cls, x, y):
        return super().__new__(cls, (x, y))

    @property
    def x(self):
        return self[0]


pt = Point(1, 2)
print(pt, pt.x, type(pt).__name__, len(pt))


class L(list):
    def __new__(cls, *args):
        print("L new", args)
        return super().__new__(cls)


l = L([1, 2])
print(l, type(l).__name__)


class LI(list):
    def __new__(cls, *args):
        return list.__new__(cls)

    def __init__(self, items):
        super().__init__(items)
        self.n = len(items)


li = LI([3, 4, 5])
print(li, li.n)


class D(dict):
    def __new__(cls, *a, **kw):
        inst = super().__new__(cls)
        inst.tag = "t"
        return inst


d = D(a=1)
print(d, d.tag)


class Zero(int):
    def __new__(cls):
        return 0


print(Zero(), type(Zero()).__name__)
print(int.__new__(int, "12"), tuple.__new__(tuple, [1]), list.__new__(list, [1]))
print(type(int.__new__(Pos, 3)).__name__)
for bad in [lambda: int.__new__(str), lambda: int.__new__(1), lambda: int.__new__(), lambda: int.__new__(bool, 1), lambda: object.__new__(Pos)]:
    try:
        bad()
    except TypeError as e:
        print(e)


# exceptions get their args from BaseException.__new__
class E1(Exception):
    def __init__(self, x):
        pass


print(E1(1).args)


class E2(Exception):
    def __new__(cls, *a):
        return super().__new__(cls)


print(E2(1, 2).args)


# __new__ is an implicit staticmethod
class S:
    def __new__(cls, *args, **kwargs):
        print("S new", cls.__name__, args, kwargs)
        return super().__new__(cls)

    def __init__(self, *args, **kwargs):
        pass


print(type(S.__dict__["__new__"]).__name__)
s = S(1, k=2)
print(type(s.__new__(S)).__name__)
print(type(S.__new__(S)).__name__)


# __new__ returning an instance of a subclass: the subclass __init__ runs
class Base:
    def __new__(cls, kind):
        return object.__new__(Child if kind else cls)

    def __init__(self, kind):
        print("Base init", type(self).__name__)


class Child(Base):
    def __init__(self, kind):
        print("Child init", kind)


Base(0)
Base(1)

for bad in [lambda: object.__new__(N, a=1), lambda: object.__new__(ValueError), lambda: object.__new__(list)]:
    try:
        bad()
    except TypeError as e:
        print(e)
