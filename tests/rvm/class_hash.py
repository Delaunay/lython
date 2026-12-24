# defining __eq__ without __hash__ sets __hash__ = None: unhashable instances


class A:
    def __eq__(self, o):
        return True


class B(A):
    pass


class C:
    pass


class D(A):
    def __hash__(self):
        return 7


class E:
    __hash__ = None


class F(D):
    def __eq__(self, o):
        return False


class G(C):
    def __eq__(self, o):
        return False

    __hash__ = C.__hash__


class H:
    def __hash__(self):
        return "x"


class Big:
    def __hash__(self):
        return 10**30


print(A.__hash__, B.__hash__, "__hash__" in A.__dict__, "__hash__" in B.__dict__)
print(C.__hash__ is object.__hash__, "__hash__" in C.__dict__)
print(list.__hash__, dict.__hash__, set.__hash__, type.__hash__ is object.__hash__)
for k in (A, B, E, F):
    try:
        hash(k())
        print("hashable", k.__name__)
    except TypeError as e:
        print(e)
print(hash(D()), type(hash(C())))
c = C()
print(object.__hash__(c) == hash(c), c.__hash__() == hash(c))
g = G()
print(hash(g) == object.__hash__(g))
print(len({C(), C(), D(), D()}), {c: 1}[c])
try:
    {A(): 1}
except TypeError as e:
    print(e)
try:
    set([B()])
except TypeError as e:
    print(e)
try:
    hash(H())
except TypeError as e:
    print(e)
print(isinstance(hash(Big()), int))
print(A().__hash__)
print(hasattr(A(), "__hash__"), hasattr(C(), "__hash__"))
try:
    object.__hash__()
except TypeError as e:
    print(e)
try:
    c.__hash__(1)
except TypeError as e:
    print(e)

# type() builds classes the same way
T = type("T", (), {"__eq__": lambda self, o: True})
print(T.__hash__)


# a class with __eq__ in a parent and __hash__ restored
class R(A):
    __hash__ = object.__hash__


r = R()
print(hash(r) == object.__hash__(r))
