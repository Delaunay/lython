# __slots__: the instances have no __dict__, the slots are member descriptors of the class
class Point:
    __slots__ = ("x", "y", "__secret")

    def __init__(self, x):
        self.x = x
        self.__secret = "hidden"

    def secret(self):
        return self.__secret


print(Point.x, type(Point.x).__name__, repr(Point.y))
print(list(Point.__dict__))
print(Point.__slots__, Point._Point__secret)
p = Point(1)
print(p.x, p.secret())


def attempt(label, f):
    try:
        print(label, f())
    except (AttributeError, TypeError) as e:
        print(label, type(e).__name__, e)


attempt("unset", lambda: p.y)
attempt("unknown", lambda: p.w)
attempt("set unknown", lambda: setattr(p, "w", 1))
attempt("__dict__", lambda: p.__dict__)
attempt("vars", lambda: vars(p))
attempt("del unset", lambda: delattr(p, "y"))
attempt("del unknown", lambda: delattr(p, "w"))
attempt("hasattr", lambda: (hasattr(p, "x"), hasattr(p, "y"), getattr(p, "y", "default")))

p.y = 2
print(p.y)
del p.y
attempt("deleted", lambda: p.y)
p.x += 10
print(p.x)

# the member descriptors
print(Point.x.__name__, Point.x.__objclass__.__name__, Point.x.__get__(p), Point.x.__get__(None, Point))
Point.y.__set__(p, 5)
print(p.y)
Point.y.__delete__(p)
attempt("after __delete__", lambda: p.y)
attempt("wrong type", lambda: Point.x.__get__(1))


# a subclass without __slots__ has a __dict__
class Point3(Point):
    pass


q = Point3(2)
q.z = 3
print(q.__dict__, q.x, q.z, vars(q))


# a subclass adding slots
class Named(Point):
    __slots__ = "name"


n = Named(3)
n.name = "n"
print(n.name, n.x, list(Named.__dict__))
attempt("named unknown", lambda: setattr(n, "other", 1))
attempt("named unset", lambda: n.y)


# '__dict__' in __slots__
class WithDict(Point):
    __slots__ = ["__dict__", "extra"]


w = WithDict(4)
w.q = 1
w.extra = 2
print(w.__dict__, w.extra, w.x)


# empty __slots__
class Empty:
    __slots__ = ()


attempt("empty", lambda: setattr(Empty(), "a", 1))


# __slots__ from other iterables
class FromDict:
    __slots__ = {"a": "doc of a", "b": None}


class FromList:
    __slots__ = ["c"]


print(list(FromDict.__dict__), list(FromList.__dict__))
f = FromDict()
f.a = 1
print(f.a)

# the errors of a class definition
try:
    class Conflict:
        __slots__ = ("a",)
        a = 1
except ValueError as e:
    print("ValueError", e)

try:
    class NotStr:
        __slots__ = (1,)
except TypeError as e:
    print("TypeError", e)

try:
    class NotIdent:
        __slots__ = ("1a",)
except TypeError as e:
    print("TypeError", e)

try:
    class TwoDicts:
        __slots__ = ("__dict__", "__dict__")
except TypeError as e:
    print("TypeError", e)

try:
    class AlreadyDict(Point3):
        __slots__ = ("__dict__",)
except TypeError as e:
    print("TypeError", e)


class Plain:
    pass


try:
    class AlreadyWeak(Plain):
        __slots__ = ("__weakref__",)
except TypeError as e:
    print("TypeError", e)


class Weak(Empty):
    __slots__ = ("__weakref__",)


print(Weak.__slots__)

try:
    class NotIterable:
        __slots__ = 3
except TypeError as e:
    print("TypeError", e)

try:
    class IntSlots(int):
        __slots__ = ("a",)
except TypeError as e:
    print("TypeError", e)


class IntNoSlots(int):
    __slots__ = ()


print(IntNoSlots(3) + 1)


# two bases with slots
class A1:
    __slots__ = ("a",)


class A2:
    __slots__ = ("b",)


try:
    class A3(A1, A2):
        pass
except TypeError as e:
    print("TypeError", e)


class E3(Empty, A1):
    __slots__ = ()


e = E3()
e.a = 1
print(e.a)
attempt("E3 unknown", lambda: setattr(e, "zz", 1))


# multiple inheritance along one layout
class B1(A1):
    __slots__ = ("b1",)


class B2(B1, Empty):
    __slots__ = ("b2",)


b = B2()
b.a, b.b1, b.b2 = 1, 2, 3
print(b.a, b.b1, b.b2)
attempt("B2 unknown", lambda: setattr(b, "c", 1))


# slots of the subclasses of the builtin types
class Stack(list):
    __slots__ = ("top",)


s = Stack([1, 2])
s.top = 2
print(s, s.top)
attempt("Stack unknown", lambda: setattr(s, "other", 1))
attempt("Stack __dict__", lambda: s.__dict__)
del s.top
attempt("Stack deleted", lambda: s.top)


class Mapping(dict):
    __slots__ = ()


attempt("Mapping unknown", lambda: setattr(Mapping(), "zz", 1))


# exceptions always have a __dict__
class Error(Exception):
    __slots__ = ("code",)


err = Error("boom")
err.code = 1
err.other = 2
print(err.code, err.other, err.args)


# properties and slots
class Temperature:
    __slots__ = ("_celsius",)

    def __init__(self, c):
        self._celsius = c

    @property
    def fahrenheit(self):
        return self._celsius * 9 / 5 + 32


print(Temperature(100).fahrenheit)


# a metaclass and __slots__
class Meta(type):
    pass


class Slotted(metaclass=Meta):
    __slots__ = ("v",)


sl = Slotted()
sl.v = 1
print(sl.v, type(Slotted).__name__)
attempt("Slotted unknown", lambda: setattr(sl, "u", 1))

# many instances
pts = [Point(i) for i in range(1000)]
print(sum(pt.x for pt in pts))
