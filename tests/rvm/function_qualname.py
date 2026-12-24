# __name__ and __qualname__ of functions, lambdas and classes follow python's rules


def top():
    pass


square = lambda x: x * x
print(top.__name__, top.__qualname__)
print(square.__name__, square.__qualname__)
print((lambda: 0).__name__, (lambda: 0).__qualname__)


# methods, nested classes, lambdas in a class body
class C:
    attr = lambda self: 1
    lambdas = [lambda: 0 for _ in range(1)]
    gen = (lambda: 0 for _ in range(1))

    def m(self):
        return [lambda: 1 for _ in range(1)]

    @staticmethod
    def s():
        def local():
            pass

        return local

    class Inner:
        def f(self):
            pass

        g = lambda: 0

        class Deeper:
            pass


print(C.__name__, C.__qualname__)
print(C.m.__qualname__, C().m.__qualname__, C.attr.__qualname__)
print(C.lambdas[0].__qualname__, next(C.gen).__qualname__, C().m()[0].__qualname__)
print(C.s().__qualname__)
print(C.Inner.__name__, C.Inner.__qualname__, C.Inner.f.__qualname__)
print(C.Inner.g.__name__, C.Inner.g.__qualname__)
print(C.Inner.Deeper.__name__, C.Inner.Deeper.__qualname__)


# functions and classes defined in functions
def outer():
    def inner():
        return lambda: 0

    class Local:
        def method(self):
            return [lambda: 0 for _ in range(1)][0]

    gen = (x for x in range(2))
    return inner, Local, gen


inner, Local, gen = outer()
print(inner.__qualname__, inner().__qualname__, inner().__name__)
print(Local.__name__, Local.__qualname__, Local.method.__qualname__)
print(Local().method().__qualname__)


# `global` names are not qualified
def make_global():
    global Made, made

    class Made:
        pass

    def made():
        pass


make_global()
print(Made.__qualname__, made.__qualname__)


# reprs use the qualified name
print(repr(inner).split(" at ")[0])
print(repr(inner()).split(" at ")[0])
print(repr(gen).split(" at ")[0])
print(repr(Local().method).split(" of ")[0])


# __qualname__ is a name of the class body, taken out of the namespace
class Body:
    seen = __qualname__


print(Body.seen, "__qualname__" in Body.__dict__)


class Renamed:
    __qualname__ = "Some.Other"


print(Renamed.__name__, Renamed.__qualname__)

try:

    class Bad:
        __qualname__ = 3

except TypeError as e:
    print(e)

# type(name, bases, ns)
X = type("X", (), {})
Y = type("Y", (), {"__qualname__": "A.Y"})
print(X.__qualname__, Y.__name__, Y.__qualname__, "__qualname__" in Y.__dict__)


# writable __name__ / __qualname__ of classes
class W:
    pass


W.__name__ = "N"
print(W.__name__, W.__qualname__)
W.__qualname__ = "Q"
print(W.__name__, W.__qualname__)
try:
    W.__qualname__ = 1
except TypeError as e:
    print(e)
try:
    int.__name__ = "x"
except TypeError as e:
    print(e)

# error messages use the qualified name
try:
    square(1, 2)
except TypeError as e:
    print(e)
try:
    C.Inner().f(1)
except TypeError as e:
    print(e)
try:
    top(x=1)
except TypeError as e:
    print(e)


# generator objects take __name__ / __qualname__ from the function when they are created
class G:
    def items(self):
        yield 1


def counter():
    yield 0


g = G().items()
print(g.__name__, g.__qualname__, repr(g).split(" at ")[0])
print(gen.__name__, gen.__qualname__)
print((x for x in "ab").__name__, (x for x in "ab").__qualname__)
counter.__name__ = "renamed"
counter.__qualname__ = "Q.renamed"
c = counter()
counter.__name__ = "later"
print(c.__name__, c.__qualname__, repr(c).split(" at ")[0])
c.__name__ = "own"
c.__qualname__ = "own.q"
list(c)
print(c.__name__, c.__qualname__, repr(c).split(" at ")[0], counter.__qualname__)
try:
    c.__name__ = 1
except TypeError as e:
    print("TypeError:", e)
try:
    del c.__qualname__
except TypeError as e:
    print("TypeError:", e)
try:
    del c.__name__
except TypeError as e:
    print("TypeError:", e)
