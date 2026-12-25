# the user subclasses of enumerate / zip / map / filter / reversed: their instances are of the
# subclass, the overridden methods (__next__, __iter__, __init__, __new__) are called
class R(reversed):
    pass
print(type(R([1, 2])).__name__, type(R(range(3))).__name__, type(R("ab")).__name__, list(R("ab")))
class E(enumerate):
    def __next__(self):
        i, v = super().__next__()
        return (i * 10, v)
e = E("ab", 1)
print(type(e).__name__, isinstance(e, enumerate), list(e), type(iter(e)) is E)
class Z(zip):
    def __init__(self, *its):
        self.n = len(its)
z = Z([1, 2], "ab")
print(type(z).__name__, z.n, list(z))
class M(map):
    def __iter__(self):
        return iter([9])
print(list(M(str, [1])), type(M(str, [1])).__name__)
class F(filter):
    count = 0
    def __next__(self):
        F.count += 1
        return super().__next__()
f = F(None, [0, 1, 2])
print(list(f), F.count)
for x in E("c"):
    print(x)
print(E.__mro__)
class E(enumerate):
    def __init__(self, it, start=0):
        super().__init__()
        self.start = start
e = E("xy", 5)
print(e.start, next(e), repr(e).startswith("<__main__.E object at"), e.__next__())
class M(map):
    def __new__(cls, *args):
        self = super().__new__(cls, *args)
        self.tag = "m"
        return self
m = M(abs, [-1, -2])
print(type(m).__name__, m.tag, list(m))
class Seq:
    def __len__(self):
        return 3
    def __getitem__(self, i):
        return i * 2
class R(reversed):
    def __next__(self):
        return super().__next__() + 100
print(list(R(Seq())), type(R(Seq())).__name__, list(R([1, 2])))
print(isinstance(R(Seq()), reversed), issubclass(R, reversed), sorted(E("ba")))
class Z(zip):
    pass
print(dict(Z("ab", [1, 2])), tuple(Z()), type(Z()).__name__)
