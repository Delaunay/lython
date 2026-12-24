import collections
from collections import namedtuple, deque, defaultdict, OrderedDict, Counter, ChainMap
from collections import UserDict, UserList, UserString

# namedtuple
Point = namedtuple("Point", ["x", "y"])
p = Point(1, y=2)
print(p, p.x, p.y, p[0], p[-1], len(p), tuple(p), p == (1, 2), isinstance(p, tuple))
print(Point._fields, Point.__name__, Point.__module__, Point.__doc__, Point.__match_args__)
print(p._replace(x=10), p._asdict(), Point._make([5, 6]), hash(p) == hash((1, 2)))
x, y = p
print(x + y, Point.x.__doc__, Point(*range(2)), sorted([Point(2, 1), Point(1, 2)]))
P3 = namedtuple("P3", "a b, c", defaults=[0, 9])
print(P3(1), P3(1, 2), P3(1, 2, 3), P3._field_defaults, P3(a=4, c=5))
R = namedtuple("R", ["ok", "def", "ok", "_x"], rename=True)
print(R._fields)
for args, kwargs in [((), {}), ((1, 2, 3), {}), ((1,), {"x": 2}), ((1,), {"z": 2})]:
    try:
        Point(*args, **kwargs)
    except TypeError as e:
        print("TypeError:", e)
try:
    namedtuple("Bad", ["a", "a"])
except ValueError as e:
    print("ValueError:", e)
try:
    namedtuple("Bad", ["class"])
except ValueError as e:
    print("ValueError:", e)
try:
    p._replace(z=1)
except ValueError as e:
    print("ValueError:", e)
try:
    p.x = 5
except AttributeError:
    print("AttributeError: can't set")


class Point3(namedtuple("Point3", "x y z")):
    __slots__ = ()

    @property
    def norm1(self):
        return abs(self.x) + abs(self.y) + abs(self.z)


q = Point3(1, -2, 3)
print(q, q.norm1, q._replace(z=0))
match p:
    case Point(x=1, y=yy):
        print("matched", yy)
Emp = namedtuple("Emp", "name age", module="mymod")
print(Emp.__module__, Emp("a", 3))

# deque
d = deque([1, 2, 3])
d.append(4)
d.appendleft(0)
print(d, len(d), d[0], d[-1], d.pop(), d.popleft(), d)
d.extend([7, 8])
d.extendleft("ab")
print(d, list(reversed(d)), 7 in d, 99 in d, d.count(7), d.index(7))
d.rotate(2)
print(d)
d.rotate(-3)
print(d)
d[0] = "first"
del d[1]
d.insert(2, "ins")
d.remove(8)
print(d, d.maxlen)
d.reverse()
print(d, bool(d), bool(deque()))
bounded = deque(range(5), maxlen=3)
print(bounded, bounded.maxlen)
bounded.append(9)
bounded.appendleft(-1)
print(bounded)
bounded.extend([10, 11, 12, 13])
print(bounded, deque(maxlen=0), deque("ab") + deque("cd"), deque([1]) * 3)
dq = deque()
for i in range(100):
    dq.append(i)
    if i % 3 == 0:
        dq.popleft()
print(len(dq), dq[0], dq[-1], sum(dq))
for args in [(), ()]:
    try:
        deque().pop()
    except IndexError as e:
        print("IndexError:", e)
try:
    deque([1])[5]
except IndexError as e:
    print("IndexError:", e)
try:
    deque(maxlen=-1)
except ValueError as e:
    print("ValueError:", e)
mutated = deque([1, 2, 3])
try:
    for v in mutated:
        mutated.append(v)
except RuntimeError as e:
    print("RuntimeError:", e)
print(deque([1, 2]) == deque([1, 2]), deque([1]) < deque([2]), deque([1, 2]) == [1, 2])
dd = deque([1, 2])
dd += [3]
dd2 = dd.copy()
dd2.append(4)
print(dd, dd2, deque[int])
rec = deque([1])
rec.append(rec)
print(rec)
cl = deque([1, 2, 3])
cl.clear()
print(cl, len(cl))

# defaultdict
dl = defaultdict(list)
for k, v in [("a", 1), ("b", 2), ("a", 3)]:
    dl[k].append(v)
print(dl, dl["a"], dict(dl), "c" in dl, dl.default_factory)
counts = defaultdict(int)
for ch in "mississippi":
    counts[ch] += 1
print(sorted(counts.items()), counts.get("z"), "z" in counts)
nd = defaultdict()
try:
    nd["missing"]
except KeyError as e:
    print("KeyError:", e)
print(nd, defaultdict(None, {1: 2}), defaultdict(lambda: "x", a=1)["b"])
cp = dl.copy()
cp["new"].append(0)
print(type(cp).__name__, sorted(cp), sorted(dl), isinstance(dl, dict))
merged = defaultdict(list, {"a": [1]}) | {"b": [2]}
print(type(merged).__name__, merged)
try:
    defaultdict(1)
except TypeError as e:
    print("TypeError:", e)
tree = lambda: defaultdict(tree)
t = tree()
t["a"]["b"]["c"] = 1
print(t["a"]["b"]["c"], list(t["a"]))

# OrderedDict
od = OrderedDict()
od["b"] = 1
od["a"] = 2
od["c"] = 3
print(od, list(od), list(od.keys()), list(od.values()), list(od.items()))
od.move_to_end("b")
print(list(od))
od.move_to_end("c", last=False)
print(list(od), od.popitem(), od.popitem(last=False), od)
o1 = OrderedDict(a=1, b=2)
o2 = OrderedDict(b=2, a=1)
print(o1 == o2, o1 == dict(b=2, a=1), dict(o1) == dict(o2), OrderedDict(), repr(OrderedDict([(1, 2)])))
print(OrderedDict.fromkeys("abc", 0), list(reversed(o1)), o1.pop("a"), o1.setdefault("z", 26), o1)
print(o1 | {"q": 1}, o1.copy(), type(o1.copy()).__name__)
try:
    OrderedDict().popitem()
except KeyError as e:
    print("KeyError:", e)
try:
    OrderedDict().move_to_end("x")
except KeyError as e:
    print("KeyError:", e)

# Counter
c = Counter("abracadabra")
print(c, c["a"], c["z"], c.most_common(2), c.most_common()[-1])
print(sorted(c.elements()), c.total(), len(c))
c.update("aaz")
c.subtract({"a": 10, "b": 1})
print(c)
print(+c, -c)
c1 = Counter(a=3, b=1)
c2 = Counter(a=1, b=2)
print(c1 + c2, c1 - c2, c1 & c2, c1 | c2, c1 == Counter(b=1, a=3))
print(Counter(["x", "y", "x"]), Counter({"k": 2}), Counter(cats=4, dogs=0), Counter())
print(Counter("aab") <= Counter("aabc"), Counter("abc") > Counter("ab"))
cc = Counter(a=1)
cc["b"] += 5
del cc["a"]
print(cc, cc.most_common(), dict(cc))
words = "the cat and the hat and the bat".split()
print(Counter(words).most_common(3))

# ChainMap
defaults = {"color": "red", "user": "guest"}
overrides = {"user": "admin"}
cm = ChainMap(overrides, defaults)
print(cm["user"], cm["color"], len(cm), sorted(cm), cm.get("missing", "?"), "color" in cm)
cm["color"] = "blue"
print(overrides, defaults, cm)
child = cm.new_child({"user": "child"})
print(child["user"], child.parents["user"], child.maps[0], len(child.maps))
del cm["color"]
print(overrides, dict(cm))
try:
    del cm["color"]
except KeyError as e:
    print("KeyError:", e)
print(ChainMap({1: 1}) | {2: 2}, ChainMap().maps)

# UserDict, UserList, UserString


class LowerDict(UserDict):
    def __setitem__(self, key, value):
        super().__setitem__(key.lower(), value)


ld = LowerDict({"A": 1})
ld["B"] = 2
print(ld, ld.data, "a" in ld, len(ld), dict(ld))
ul = UserList([3, 1, 2])
ul.sort()
ul.append(4)
print(ul, ul[1:], type(ul[1:]).__name__, ul + [5], len(ul), ul.data)
us = UserString("hello")
print(us.upper(), us[1:3], us + "!", len(us), us == "hello", type(us.upper()).__name__)

# collections.abc
import collections.abc as cabc
from collections.abc import Iterable, Iterator, Mapping, MutableMapping, Sequence, Callable
print(isinstance([], Sequence), isinstance((), Sequence), isinstance("", Sequence), isinstance({}, Sequence))
print(isinstance({}, Mapping), isinstance({}, MutableMapping), isinstance(OrderedDict(), MutableMapping))
print(isinstance(iter([]), Iterator), isinstance([], Iterator), isinstance([], Iterable), isinstance(5, Iterable))
print(isinstance(len, Callable), isinstance(lambda: 0, Callable), isinstance(int, Callable), isinstance(1, Callable))
print(isinstance(1, cabc.Hashable), isinstance([], cabc.Hashable), isinstance({}, cabc.Sized), isinstance(set(), cabc.Set))
print(isinstance(frozenset(), cabc.MutableSet), isinstance(set(), cabc.MutableSet), isinstance(range(3), cabc.Sequence))
print(isinstance(deque(), cabc.MutableSequence), isinstance({}.keys(), cabc.KeysView), isinstance({}.items(), cabc.Set))
print(isinstance((x for x in []), cabc.Generator), isinstance("abc", cabc.Container), isinstance([], cabc.Reversible))
print(issubclass(list, cabc.MutableSequence), issubclass(tuple, cabc.MutableSequence), issubclass(dict, cabc.Collection))
print(cabc.Mapping.__module__, collections.abc.Iterable.__name__, collections.abc is cabc)


class Bag(cabc.MutableSet):
    def __init__(self, items=()):
        self.items = list(dict.fromkeys(items))

    def __contains__(self, x):
        return x in self.items

    def __iter__(self):
        return iter(self.items)

    def __len__(self):
        return len(self.items)

    def add(self, x):
        if x not in self.items:
            self.items.append(x)

    def discard(self, x):
        if x in self.items:
            self.items.remove(x)


b = Bag([1, 2, 3])
print(sorted(b | {4}), sorted(b & {2, 3, 9}), b <= {1, 2, 3, 4}, b.isdisjoint([7]))
b -= {1}
print(sorted(b), isinstance(b, cabc.Set), isinstance(b, cabc.Hashable))


class Fib(cabc.Sequence):
    def __getitem__(self, i):
        if i >= 10:
            raise IndexError(i)
        a, b = 0, 1
        for _ in range(i):
            a, b = b, a + b
        return a

    def __len__(self):
        return 10


f = Fib()
print(list(f), f.index(8), f.count(1), 13 in f, list(reversed(f))[:3])


class Incomplete(cabc.Mapping):
    pass


try:
    Incomplete()
except TypeError as e:
    print("TypeError:", e)


class Registry(cabc.Mapping):
    def __init__(self, data):
        self._data = data

    def __getitem__(self, key):
        return self._data[key]

    def __iter__(self):
        return iter(self._data)

    def __len__(self):
        return len(self._data)


reg = Registry({"a": 1, "b": 2})
print(dict(reg), list(reg.items()), reg.get("z", 0), reg == {"a": 1, "b": 2}, "a" in reg, list(reg.values()))

# namedtuple's __new__ is generated from source (eval): its signature is the fields
NT = namedtuple("NT", "a b c", defaults=[3])
for args, kwargs in [((1,), {}), ((1, 2, 3, 4), {}), ((1, 2), {"d": 4}), ((1, 2), {"a": 1}), ((), {"b": 2, "a": 1})]:
    try:
        print(NT(*args, **kwargs))
    except TypeError as e:
        print("TypeError", e)
print(NT.__new__.__defaults__, NT.__new__.__name__, NT.__new__.__qualname__, NT.__new__.__doc__)
print(NT.__new__.__module__, NT.__new__.__code__.co_filename)
