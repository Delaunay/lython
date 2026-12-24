import copy

# builtins
lst = [1, [2, 3], {"a": [4]}]
s = copy.copy(lst)
d = copy.deepcopy(lst)
print(s == lst, s is lst, s[1] is lst[1], d[1] is lst[1], d[2]["a"] is lst[2]["a"], d == lst)
t = (1, 2)
print(copy.copy(t) is t, copy.deepcopy(t) is t)
t2 = (1, [2])
dt = copy.deepcopy(t2)
print(dt == t2, dt is t2, dt[1] is t2[1])
print(copy.copy({1, 2}), copy.deepcopy(frozenset({1})), copy.copy("s"), copy.deepcopy(3.5), copy.copy(None))
print(copy.copy(int) is int, copy.deepcopy(len) is len, copy.copy(range(3)))
dd = {"k": [1], "j": (2, [3])}
cd = copy.deepcopy(dd)
cd["k"].append(9)
cd["j"][1].append(9)
print(dd, cd)

# recursive structures and the memo
rec = [1]
rec.append(rec)
rc = copy.deepcopy(rec)
print(rc[1] is rc, rc is not rec, len(rc))
shared = [0]
pair = [shared, shared]
pc = copy.deepcopy(pair)
print(pc[0] is pc[1], pc[0] is not shared)
memo = {}
x = [1, 2]
y = copy.deepcopy(x, memo)
print(memo[id(x)] is y, copy.deepcopy(x, memo) is y)


# instances
class Point:
    def __init__(self, x, y):
        self.x = x
        self.y = y
        self.tags = []

    def __repr__(self):
        return f"Point({self.x}, {self.y}, {self.tags})"


p = Point(1, 2)
p.tags.append("a")
p1 = copy.copy(p)
p2 = copy.deepcopy(p)
p.tags.append("b")
print(p, p1, p2, type(p1).__name__, p1.tags is p.tags, p2.tags is p.tags)


class Slotted:
    __slots__ = ("a", "b")

    def __init__(self):
        self.a = [1]


sl = Slotted()
sc = copy.copy(sl)
sd = copy.deepcopy(sl)
print(sc.a is sl.a, sd.a == sl.a, sd.a is sl.a, hasattr(sc, "b"))


class WithCopy:
    def __init__(self, v):
        self.v = v

    def __copy__(self):
        print("__copy__ called")
        return WithCopy(self.v + 1)

    def __deepcopy__(self, memo):
        print("__deepcopy__ called", type(memo).__name__)
        return WithCopy(copy.deepcopy(self.v, memo))


w = WithCopy(1)
print(copy.copy(w).v, copy.deepcopy(w).v)
nested = copy.deepcopy([w, w])
print(nested[0] is nested[1])


class State:
    def __init__(self):
        self.a = 1
        self.cache = "big"

    def __getstate__(self):
        state = self.__dict__.copy()
        del state["cache"]
        return state

    def __setstate__(self, state):
        self.__dict__.update(state)
        self.cache = "rebuilt"


st = copy.copy(State())
print(st.a, st.cache)


class Reduced:
    def __init__(self, a, b):
        self.a, self.b = a, b

    def __reduce__(self):
        return (Reduced, (self.a, self.b))


r = copy.deepcopy(Reduced([1], 2))
print(type(r).__name__, r.a, r.b)


class MyList(list):
    def __init__(self, items, name):
        super().__init__(items)
        self.name = name


ml = MyList([1, [2]], "n")
mc = copy.copy(ml)
md = copy.deepcopy(ml)
print(type(mc).__name__, mc, mc.name, mc[1] is ml[1], md, md[1] is ml[1], md.name)


class MyDict(dict):
    pass


mdict = MyDict(a=[1])
print(type(copy.copy(mdict)).__name__, copy.copy(mdict), copy.deepcopy(mdict)["a"] is mdict["a"])


class MyTuple(tuple):
    pass


mt = MyTuple((1, [2]))
mtc = copy.deepcopy(mt)
print(type(mtc).__name__, mtc, mtc[1] is mt[1])


class Holder:
    pass


h = Holder()
h.self_ref = h
hc = copy.deepcopy(h)
print(hc.self_ref is hc, hc is not h)


def f():
    pass


print(copy.copy(f) is f, copy.deepcopy(f) is f, copy.deepcopy(Point) is Point)
print(copy.Error.__name__, issubclass(copy.error, Exception))
