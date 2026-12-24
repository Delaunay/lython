# user subclasses of list, dict, set, tuple and int
class Stack(list):
    def push(self, x):
        self.append(x)

    def peek(self):
        return self[-1]


s = Stack([1, 2])
s.push(3)
print(s, len(s), s.peek(), type(s).__name__, isinstance(s, list), isinstance(s, Stack))


class Counter(dict):
    def __missing__(self, key):
        return 0

    def total(self):
        return sum(self.values())


c = Counter()
c["a"] += 2
print(c["a"], c["zzz"], c.total(), type(c).__name__)


class Meters(int):
    def describe(self):
        return str(int(self)) + "m"


m = Meters(5)
print(m + 1, m.describe(), type(m).__name__)


class Registry(dict):
    def __init__(self, owner):
        super().__init__(a=1)
        self.owner = owner

    def __repr__(self):
        return "Registry(" + self.owner + ")"


r = Registry("me")
r["b"] = 2
print(r, sorted(r.items()), r.owner, len(r))


class Bag(set):
    def __contains__(self, item):
        return True


print(42 in Bag([1]), len(Bag([1, 1, 2])), sorted(Bag([3, 1])))


class Pair(tuple):
    def first(self):
        return self[0]


p = Pair((7, 8))
print(p.first(), p, len(p), p + (9,), isinstance(p, tuple))


class Doubling(list):
    def __getitem__(self, i):
        return list.__getitem__(self, i) * 2 if False else 2 * super().__getitem__(i)

    def __add__(self, other):
        return "added"


d = Doubling([1, 2])
print(d[1], d + [3], [3] + d, d == [1, 2])

# the descriptors of the class of a builtin subclass instance (data descriptors before the
# instance attributes)
class Desc:
    def __get__(self, obj, owner=None):
        return ("get", type(obj).__name__, owner.__name__)


class DataDesc(Desc):
    def __set__(self, obj, value):
        raise AttributeError("read only")


class DescInt(int):
    d = Desc()
    dd = DataDesc()


di = DescInt(4)
print(di.d, di.dd, DescInt.d)
di.__dict__["d"] = "instance"
di.__dict__["dd"] = "instance"
print(di.d, di.dd)
