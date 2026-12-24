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
