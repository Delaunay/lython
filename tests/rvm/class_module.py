# __module__ of classes: the module __name__ when the class is created
from importpkg.sub.deep import Deep, DeepError, Made


class C:
    "doc"
    seen = __module__


class D(C):
    pass


print(C.__module__, C.seen, D.__module__, C().__module__)
print(list(C.__dict__)[:2], list(D.__dict__)[:1])
print(int.__module__, ValueError.__module__, object.__module__, type.__module__)

# reprs of classes and instances name the module (but not builtins)
print(repr(C), repr(D), repr(int), repr(ValueError))
print(repr(C()).split(" at ")[0])


def factory():
    class Local:
        pass

    return Local


print(repr(factory()), factory().__module__)


class Outer:
    class Inner:
        pass


print(repr(Outer.Inner), Outer.Inner.__module__)

# classes of an imported module
print(Deep.__module__, Deep.Nested.__module__, DeepError.__module__, Made.__module__)
print(repr(Deep), repr(Deep.Nested), repr(Made))
print(repr(Deep()).split(" at ")[0])
print(repr(DeepError("x")), str(DeepError("x")))

# type(name, bases, ns) uses the calling module
X = type("X", (), {})
Y = type("Y", (), {"__module__": "given"})
print(X.__module__, repr(X), Y.__module__, repr(Y))


# __module__ is an ordinary entry of the namespace
class E:
    __module__ = "custom"


print(E.__module__, repr(E))
C.__module__ = "elsewhere"
print(C.__module__, C.__dict__["__module__"], repr(C), D.__module__)


# the special attributes of a class cannot be deleted, builtin types are immutable
class F:
    """doc"""


for attr in ["__module__", "__name__", "__qualname__", "__doc__", "__bases__", "__dict__", "__mro__"]:
    try:
        delattr(F, attr)
        print("deleted", attr)
    except (TypeError, AttributeError) as e:
        print(type(e).__name__ + ":", e)
print(F.__module__, F.__name__, F.__qualname__, F.__doc__, F.__dict__["__module__"])
for t in [int, dict]:
    try:
        del t.__module__
    except TypeError as e:
        print("TypeError:", e)
try:
    del str.upper
except TypeError as e:
    print("TypeError:", e)
print(int.__module__, "abc".upper())

# builtin types do not accept attribute assignment either
for t in [int, str, dict, object, type, bool]:
    for attr in ["foo", "__module__", "__name__", "__qualname__", "__doc__"]:
        try:
            setattr(t, attr, "x")
            print("set", attr)
        except TypeError as e:
            print("TypeError:", e)
try:
    int.foo = 1
except TypeError as e:
    print("TypeError:", e)
print(hasattr(int, "foo"), int.__module__, int.__name__, str.__qualname__)


class G(int):
    pass


G.foo = 1
G.__module__ = "g"
print(G.foo, G.__module__)

# builtin exception classes are immutable types too, their user subclasses are not
for t in [BaseException, Exception, ValueError, KeyError, UnicodeDecodeError]:
    for attr in ["foo", "__module__", "__name__", "__doc__"]:
        try:
            setattr(t, attr, "x")
            print("set", attr)
        except TypeError as e:
            print("TypeError:", e)
        try:
            delattr(t, attr)
            print("del", attr)
        except TypeError as e:
            print("TypeError:", e)
try:
    ValueError.foo = 1
except TypeError as e:
    print("TypeError:", e)
try:
    del Exception.__init__
except TypeError as e:
    print("TypeError:", e)
print(hasattr(ValueError, "foo"), ValueError.__module__, ValueError.__name__)


class MyError(ValueError):
    pass


MyError.foo = 1
MyError.__module__ = "m"
print(MyError.foo, MyError.__module__)
del MyError.foo
print(hasattr(MyError, "foo"))
try:
    raise MyError("boom")
except ValueError as e:
    print(type(e).__name__, e, e.args)
