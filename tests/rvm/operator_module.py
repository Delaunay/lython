import operator
from operator import itemgetter, attrgetter, methodcaller

print(operator.add(1, 2), operator.sub(5, 3), operator.mul(3, 4), operator.truediv(7, 2))
print(operator.floordiv(7, 2), operator.mod(7, 3), operator.pow(2, 10), operator.neg(3), operator.pos(-3))
print(operator.abs(-4), operator.invert(5), operator.inv(0), operator.lshift(1, 4), operator.rshift(32, 2))
print(operator.and_(12, 10), operator.or_(12, 10), operator.xor(12, 10), operator.not_(0), operator.truth([]))
print(operator.lt(1, 2), operator.le(2, 2), operator.eq(1, 1.0), operator.ne(1, 2), operator.ge(1, 2), operator.gt(3, 2))
print(operator.is_(None, None), operator.is_not(1, None), operator.concat([1], [2]), operator.contains("abc", "b"))
print(operator.countOf([1, 2, 1, 1], 1), operator.indexOf("abc", "c"), operator.index(7))
print(operator.getitem([10, 20, 30], 1), operator.getitem("hello", slice(1, 3)))
lst = [1, 2, 3]
operator.setitem(lst, 0, 9)
operator.delitem(lst, 1)
print(lst, operator.length_hint([1, 2, 3]), operator.length_hint(iter(range(5))), operator.length_hint(42, 7))
print(operator.call(max, 1, 5, 2), operator.__add__(1, 1), operator.__lt__(1, 0))


class Vec:
    def __init__(self, x):
        self.x = x

    def __matmul__(self, other):
        return self.x * other.x

    def __iadd__(self, other):
        self.x += other
        return self


print(operator.matmul(Vec(3), Vec(4)))
v = Vec(1)
print(operator.iadd(v, 5) is v, v.x)
print(operator.iadd(1, 2), operator.isub(5, 1), operator.imul([1], 2), operator.iconcat([1], (2,)))
s = [1]
print(operator.iadd(s, [2]) is s, s, operator.ipow(2, 3), operator.ior({1}, {2}), operator.itruediv(1, 4))
try:
    operator.concat(1, 2)
except TypeError as e:
    print("TypeError:", e)
try:
    operator.indexOf([1], 5)
except ValueError as e:
    print("ValueError:", e)

# itemgetter
g = itemgetter(1)
print(g([1, 2, 3]), g("ab"), repr(g))
g2 = itemgetter(0, 2)
print(g2("abc"), repr(g2), itemgetter("k")({"k": 5}))
rows = [("b", 2), ("a", 3), ("c", 1)]
print(sorted(rows, key=itemgetter(1)), sorted(rows, key=itemgetter(0)))
print(list(map(itemgetter(slice(None, 1)), ["xy", "zw"])))


# attrgetter
class P:
    def __init__(self, name, inner=None):
        self.name = name
        self.inner = inner


p = P("outer", P("in"))
print(attrgetter("name")(p), attrgetter("inner.name")(p), attrgetter("name", "inner.name")(p))
print(repr(attrgetter("name")), repr(attrgetter("a.b", "c")))
print([n for n in map(attrgetter("name"), [P("x"), P("y")])])
try:
    attrgetter(1)
except TypeError as e:
    print("TypeError:", e)

# methodcaller
m = methodcaller("upper")
print(m("abc"), methodcaller("split", ",")("a,b"), methodcaller("replace", "a", "b", 1)("aaa"))
print(repr(methodcaller("split", ",", maxsplit=1)), methodcaller("split", ",", maxsplit=1)("a,b,c"))
print(sorted(["Bb", "aa", "C"], key=methodcaller("lower")))
from functools import reduce
print(reduce(operator.mul, range(1, 6)), list(map(operator.neg, [1, -2])))
