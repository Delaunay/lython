# the builtin types have their own dunders: object's are the identity / NotImplemented /
# <... object at 0x...>; the rounding and divmod dunders of the numbers; the order of the views
import math
import types

# object.__eq__ / __lt__ / __repr__ / __format__ are object's, the builtin types define theirs
print(object.__eq__([1], [1]), list.__eq__([1], [1]), object.__eq__(1, 1), object.__ne__([1], [1]))
print(object.__lt__(1, 2), int.__lt__(1, 2), object.__ne__(1, 2), object.__eq__(None, None))
print(object.__repr__([1]).startswith("<list object at 0x"), object.__repr__(None).startswith("<NoneType object at"))
print(object.__repr__(int).startswith("<type object at 0x"), object.__repr__ is list.__repr__)
print(object.__format__(5, ""), object.__format__([1], ""), list.__format__ is object.__format__)
for bad in (lambda: object.__format__(5, "03"), lambda: format([1], "x"), lambda: object.__format__(1, 2)):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)
print(int.__format__(5, "03"), float.__format__(1.5, ".2f"), str.__format__("a", ">3"), complex.__format__(1j, ""))
print(int.__format__(True, ""), bool.__format__ is int.__format__, int.__format__ is object.__format__)
print(int.__repr__(5), float.__repr__(1.5), list.__repr__([1]), type(None).__repr__(None), slice.__repr__(slice(1)))
print(NotImplemented.__repr__(), (...).__repr__(), None.__repr__(), type(len.__repr__).__name__)
print(int.__eq__(1, 1.0), int.__eq__(1, "a"), float.__lt__(1.0, "a"), float.__eq__(1.0, 1))
print(list.__lt__([1], [2]), list.__eq__([1], (1,)), tuple.__eq__((1,), [1]), str.__eq__("a", 1), str.__lt__("a", "b"))
print(slice(1, 2) == slice(1, 2), slice(1, 2) != slice(1, 3), slice(1).__eq__(slice(1)), slice.__eq__ is object.__eq__)
lst = []
print(lst.append == lst.append, [].append == [].append, hash(lst.append) == hash(lst.append))
class A:
    def f(self):
        pass
a = A()
print(a.f == a.f, a.f.__eq__(a.f), A().f == A().f, hash(a.f) == hash(a.f), len({a.f, a.f}))
print(object.__eq__(a, a), object.__ne__(a, a), object.__ne__(a, 1), object.__repr__(a).startswith("<__main__.A object"))
print(hash(slice(1, 2)) == hash(slice(1, 2)), len({slice(1, 2), slice(1, 2), slice(2)}))
class I(int):
    pass
print(format(I(5), "03"), I(5).__format__("x"), I(5) == 5, I(5).__eq__(5), I(5).__round__(-1), divmod(I(7), 2))

# round, math.floor / ceil / trunc, divmod and the dunders of int / float
print(round(2.5), round(3.7), round(1.2345, 2), round(15, -1), round(-0.5), round(2.675, 2))
print((2.5).__round__(), (7).__round__(-1), (2.567).__round__(1), (7).__round__(), float.__round__(2.5, None))
print((3.7).__trunc__(), (-3.7).__floor__(), (3.2).__ceil__(), (5).__floor__(), (5).__ceil__(), (5).__trunc__())
print(True.__floor__(), (10**20).__ceil__(), (1e20).__floor__(), int.__trunc__(-4))
print((7).__divmod__(2), (7.5).__divmod__(2), (7).__rdivmod__(30), divmod(-7, 2), int.__divmod__(7, 2.0), (7.0).__rdivmod__(2))
print((7).__getnewargs__(), (1.5).__getnewargs__(), (1j).__getnewargs__(), "a".__getnewargs__(), (1,).__getnewargs__())
print((1 + 2j).__complex__(), complex.__complex__(3j))
print("%d".__rmod__(1), str.__rmod__("a", "b%s"), b"%d".__rmod__(1), bytes.__rmod__(b"a", b"b%s"))
for bad in (lambda: math.floor(float("inf")), lambda: (float("nan")).__ceil__()):
    try:
        bad()
    except (TypeError, OverflowError, ValueError) as e:
        print(type(e).__name__, e)
class R:
    def __round__(self, n=None):
        return ("r", n)
    def __floor__(self):
        return "f"
    def __ceil__(self):
        return "c"
    def __trunc__(self):
        return "t"
print(round(R()), round(R(), 2), round(R(), ndigits=3), math.floor(R()), math.ceil(R()), math.trunc(R()))
class D:
    def __divmod__(self, o):
        return "dm"
    def __rdivmod__(self, o):
        return "rdm"
print(divmod(D(), 1), divmod(1, D()), divmod(D(), D()))
class F(float):
    def __round__(self, n=None):
        return "F.round"
    def __rdivmod__(self, o):
        return "F.rdivmod"
print(round(F(1.5)), divmod(1.0, F(2.0)), divmod(F(7.0), 2))
for bad in (lambda: round(A()), lambda: divmod(A(), 1), lambda: divmod(1, A())):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)

# functions and types are called through __call__
def f(x):
    return x + 1
print(f.__call__(1), type.__call__(int, "3"), int.__call__("4"), len.__call__([1]), a.f.__call__())
print(type(len).__call__ is type(len).__call__, type(f).__call__(f, 2))

# property.__get__ / __set__ / __delete__
class C:
    @property
    def p(self):
        return 5
    @p.setter
    def p(self, v):
        self._p = v
    @p.deleter
    def p(self):
        print("deleted")
c = C()
print(C.p.__get__(c, C), C.p.__get__(c), C.p.__get__(None, C) is C.p)
C.p.__set__(c, 3)
print(c._p)
C.p.__delete__(c)

# the keys and items views are ordered like sets, mappingproxy | mapping
d = {1: 2, 3: 4}
print(d.keys() <= {1, 3}, d.keys() < {1, 3}, d.keys() >= {1}, d.keys() > {1}, d.items() <= {(1, 2), (3, 4)})
print({1} < d.keys(), {1, 3, 5} >= d.keys(), d.keys() <= {3: 0, 1: 0}.keys(), d.items() < d.items())
print(d.keys().__le__({1, 3}), d.keys().__lt__([1]), d.items().__ge__(frozenset()), d.keys().__gt__(d.values()))
for bad in (lambda: d.keys() <= [1], lambda: d.values() <= {1}, lambda: d.keys() < 1):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)
mp = types.MappingProxyType({1: 2})
print(mp | {3: 4}, {3: 4} | mp, mp | mp, mp.__or__({5: 6}), mp.__ror__({0: 0}))
def ior():
    x = mp
    x |= {7: 8}
for bad in (lambda: mp | [1], ior, lambda: mp.__ior__({})):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)
