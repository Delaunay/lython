# annotation scopes (PEP 695): in a class body, the type parameters, the value of a type alias,
# the bounds, the bases and the annotations of a generic see the class variables
Y = "global Y"


class A:
    T = 1
    Y = int
    type X[T] = (T, Y)  # the class variable T is seen before the type parameter (python 3.12)
    type Z = Y
    def f[T](self, x: T, y: Y) -> T:
        return x
    class B[T](list[Y]):
        pass
    type W[T: Y, U: (Y, str)] = T


print(A.X.__value__, A.Z.__value__, A.f.__annotations__, A.B.__orig_bases__)
W = A.W.__type_params__
print(W[0].__bound__, W[1].__constraints__, A().f(3, 4))


# the class variables come before the variables of the enclosing function, then the globals
def make():
    Y = str
    K = "closure K"

    class C:
        Y = float
        type X = Y
        type G = K
        type H = Y
        del Y
        def h[T](self) -> Y:
            pass

    return C


C = make()
print(C.X.__value__, C.G.__value__, C.H.__value__, C.h.__annotations__)


# the class namespace (the class once it is built): a later assignment is seen, a deletion too
class D:
    type X = V
    V = 2


D.V = 3
print(D.X.__value__)


class E:
    type X = V
    V = 2


del E.V
try:
    E.X.__value__
except NameError as e:
    print("NameError", e)


# a name the class does not define is a global
class F:
    type X = Y
    type Missing = undefined_name


print(F.X.__value__)
try:
    F.Missing.__value__
except NameError as e:
    print("NameError", e)


# __prepare__: the mapping the body runs in
class Meta(type):
    @classmethod
    def __prepare__(mcs, name, bases):
        return Namespace()


class Namespace(dict):
    def __getitem__(self, key):
        if key == "Magic":
            return "magic"
        return super().__getitem__(key)


class G(metaclass=Meta):
    type X = Magic
    type Z = Y
    seen = X.__value__  # while the body runs: the mapping


print(G.seen, G.Z.__value__, G.X.__value__)  # the value is evaluated once


# nested classes: each annotation scope sees its own class
class Outer:
    Y = "outer"

    class Inner:
        type X = Y
    type Z = Y

    class Gen[T](dict[T, Y]):
        type V = Y
        Y = "gen"


print(Outer.Inner.X.__value__, Outer.Z.__value__, Outer.Gen.__orig_bases__, Outer.Gen.V.__value__)


# the methods of a generic class still do not see the class variables, super() works
class Base:
    def who(self):
        return "base"


class H:
    N = 5

    class Sub[T](Base):
        N = 6

        def who(self):
            try:
                N
            except NameError as e:
                return super().who() + " " + str(e)

    def m[T](self) -> object:
        return __class__


print(H.Sub().who(), H().m() is H)


# the lazy functions are named after the alias and the type parameter
class Names:
    type X = __import__("sys")._getframe().f_code.co_name
    def f[T: __import__("sys")._getframe().f_code.co_name](self):
        pass


print(Names.X.__value__, Names.f.__type_params__[0].__bound__)
