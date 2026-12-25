# weakref: ref, callbacks, hash / eq, proxies, WeakValueDictionary, WeakKeyDictionary, WeakSet,
# WeakMethod, finalize. The objects are freed by gc.collect() (python frees most of them when
# their last reference goes away: the output is the same)
import gc
import weakref


class C:
    def __init__(self, name="c"):
        self.name = name

    def method(self):
        return "method of " + self.name

    def __repr__(self):
        return "C(%s)" % self.name


# ---------------------------------------------------------------- ref
o = C("a")
r = weakref.ref(o)
print(r() is o, type(r) is weakref.ref, weakref.ref is weakref.ReferenceType)
print(r is weakref.ref(o), weakref.getweakrefcount(o))
print(isinstance(r, weakref.ref), callable(r))
del o
gc.collect()
print(r(), r() is None)

# callbacks: called with the reference once the object is freed
log = []


def callback(ref):
    log.append(ref is r2)


o = C("b")
r2 = weakref.ref(o, callback)
plain = weakref.ref(o)
print(r2 is not plain, r2.__callback__ is callback, plain.__callback__)
print(weakref.getweakrefcount(o), len(weakref.getweakrefs(o)))
print(weakref.getweakrefs(o)[0] is plain)
del o
gc.collect()
print(log, r2(), r2.__callback__, weakref.getweakrefcount(r2))

# the callback of a reference that is itself freed is not called
log = []
o = C("c")
r3 = weakref.ref(o, lambda ref: log.append("never"))
del r3
del o
gc.collect()
print(log)

# several callbacks, an exception in a callback does not stop the others
log = []
o = C("d")
refs = [weakref.ref(o, lambda ref, i=i: log.append(i)) for i in range(3)]
del o
gc.collect()
print(sorted(log))

# hash and equality
a = C("e")
b = C("f")
ra = weakref.ref(a)
rb = weakref.ref(b)
ra2 = weakref.ref(a, callback)
print(ra == ra2, ra != rb, ra == rb, hash(ra) == hash(a), hash(ra2) == hash(a))
d = {ra: 1}
print(d[ra2], ra2 in d)
h = hash(ra)
del a
gc.collect()
print(hash(ra) == h, ra == ra2, ra == ra)
del b
gc.collect()
try:
    hash(rb)
except TypeError as e:
    print("TypeError:", e)
print(ra != weakref.ref(C), ra.__eq__(1))

# repr
o = C("g")
r = weakref.ref(o)
print(repr(r).startswith("<weakref at 0x"), "; to 'C' at 0x" in repr(r))
del o
gc.collect()
print(repr(r).endswith("; dead>"))

# what can be weakly referenced


def f():
    pass


def gen():
    yield 1


class Slots:
    __slots__ = ("a",)


class SlotsWeak:
    __slots__ = ("a", "__weakref__")


class L(list):
    pass


class D(dict):
    pass


class I(int):
    pass


class T(tuple):
    pass


class S(str):
    pass


class E(Exception):
    pass


keep = []
for value in [1, 1.5, "s", (1,), [1], {}, None, object(), b"b", bytearray(), Exception(), range(3),
              C(), f, gen(), {1}, frozenset(), C, len, C().method, weakref, Slots(), SlotsWeak(),
              L(), D(), I(1), T(), S("x"), E(), weakref.ref(C)]:
    try:
        keep.append(weakref.ref(value))
        print(type(value).__name__, "ok")
    except TypeError as e:
        print(type(value).__name__, "TypeError:", e)

try:
    class Twice(SlotsWeak):
        __slots__ = ("__weakref__",)
except TypeError as e:
    print("TypeError:", e)

# a subclass of ref (weakref.py's KeyedRef)


class Keyed(weakref.ref):
    __slots__ = ("key",)

    def __new__(cls, ob, callback, key):
        self = weakref.ref.__new__(cls, ob, callback)
        self.key = key
        return self

    def __init__(self, ob, callback, key):
        super().__init__(ob, callback)


log = []
o = C("h")
k = Keyed(o, lambda ref: log.append(ref.key), "the key")
print(type(k).__name__, k() is o, k.key, isinstance(k, weakref.ref), k is not weakref.ref(o))
del o
gc.collect()
print(log, k())

# ---------------------------------------------------------------- proxy
o = C("p")
p = weakref.proxy(o)
print(p.name, p.method(), type(p) is weakref.ProxyType)
p.name = "q"
print(o.name, str(p), weakref.getweakrefcount(o) > 0)
lst = [3, 1, 2]


class Box(list):
    pass


bx = Box([3, 1, 2])
pb = weakref.proxy(bx)
print(len(pb), pb[0], sorted(pb), 2 in pb, list(iter(pb)), pb + [4])
cp = weakref.proxy(f)
print(type(cp) is weakref.CallableProxyType, cp())
pl = []
pc = weakref.proxy(o, lambda proxy: pl.append(type(proxy).__name__))
del o
gc.collect()
try:
    p.name
except ReferenceError as e:
    print("ReferenceError:", e)
print(pl)

# ---------------------------------------------------------------- WeakValueDictionary
wvd = weakref.WeakValueDictionary()
x, y = C("x"), C("y")
wvd["x"] = x
wvd["y"] = y
print(len(wvd), sorted(wvd.keys()), wvd["x"] is x, "y" in wvd)
del x
gc.collect()
print(len(wvd), list(wvd.keys()), wvd.get("x"), "x" in wvd)
try:
    wvd["x"]
except KeyError as e:
    print("KeyError:", e)
print(sorted(wvd.items()), wvd.pop("y") is y, len(wvd))

# ---------------------------------------------------------------- WeakKeyDictionary
wkd = weakref.WeakKeyDictionary()
k1, k2 = C("k1"), C("k2")
wkd[k1] = 1
wkd[k2] = 2
print(len(wkd), wkd[k1], k2 in wkd)
del k1
gc.collect()
print(len(wkd), list(wkd.values()), [k.name for k in wkd])

# ---------------------------------------------------------------- WeakSet
ws = weakref.WeakSet()
m1, m2, m3 = C("m1"), C("m2"), C("m3")
ws.add(m1)
ws.add(m2)
ws.add(m3)
print(len(ws), m1 in ws)
del m2
gc.collect()
print(len(ws), sorted(c.name for c in ws))
ws.discard(m1)
print(len(ws), list(ws))

# ---------------------------------------------------------------- WeakMethod
obj = C("wm")
wm = weakref.WeakMethod(obj.method)
print(wm()(), wm() == obj.method, wm == weakref.WeakMethod(obj.method))
del obj
gc.collect()
print(wm())

# ---------------------------------------------------------------- finalize
log = []
o = C("fin")
fin = weakref.finalize(o, log.append, "finalized")
print(fin.alive, fin.peek()[0] is o, fin.atexit)
del o
gc.collect()
print(log, fin.alive, fin())

o = C("detach")
fin = weakref.finalize(o, log.append, "never")
print(fin.detach()[0] is o, fin.alive)
fin2 = weakref.finalize(o, lambda *a, **k: log.append((a, k)), 1, 2, x=3)
print(fin2(), fin2(), log[-1])

# finalize at exit: run by atexit (after the program, see the end of the output)
keep_alive = C("exit")
weakref.finalize(keep_alive, print, "finalize at exit")
print("end")
