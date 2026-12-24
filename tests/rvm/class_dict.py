# C.__dict__ is a read only mappingproxy, obj.__dict__ a live dict


def public(names):
    return [n for n in names if not n.startswith("__")]


class Base:
    "Base doc"
    x = 1

    def m(self):
        return "m"

    @staticmethod
    def s():
        return "s"


class Derived(Base):
    y = 2


d = Base.__dict__
print(type(d).__name__, repr(type(d)))
print(d["x"], "x" in d, "y" in d, "m" in d, len(d) > 0, bool(d))
print(public(d), public(d.keys()), public(list(d)))
print([v for k, v in d.items() if k == "x"], 1 in d.values())
print(d.get("x"), d.get("nope"), d.get("nope", 3))
print(d["__doc__"], d["m"](None), type(d["s"]).__name__)
print(isinstance(d, dict), type(d.copy()).__name__, public(d.copy()))
print(type(d.keys()).__name__, type(d.values()).__name__, type(d.items()).__name__)
print(public(dict(d)), public(dict(**{k: v for k, v in d.items()})))
merged = {}
merged.update(d)
print(public(merged))

# only the class's own namespace
print(public(Derived.__dict__), "x" in Derived.__dict__, Derived.__dict__["y"])

# a live view
Base.z = 3
print("z" in d, d["z"], public(d))
del Base.z
print("z" in d)

# read only
try:
    d["x"] = 2
except TypeError as e:
    print("TypeError:", e)
try:
    del d["x"]
except TypeError as e:
    print("TypeError:", e)
try:
    d["nope"]
except KeyError as e:
    print("KeyError:", e)
try:
    Base.__dict__ = {}
except AttributeError as e:
    print("AttributeError:", e)
try:
    del Base.__dict__
except (AttributeError, TypeError) as e:
    print(type(e).__name__)
try:
    d.attr = 1
except AttributeError:
    print("AttributeError: mappingproxy attributes are read only")
print(Base.x)

# methods and attributes found through the namespaces of the mro
def find(cls, name):
    for c in cls.__mro__:
        if name in c.__dict__:
            return c.__name__
    return None


print(find(Derived, "x"), find(Derived, "y"), find(Derived, "nope"))


# instances: obj.__dict__ is the live attribute dict
class P:
    def __init__(self, a):
        self.a = a


p = P(1)
pd = p.__dict__
print(pd, pd is p.__dict__)
p.b = 2
print(pd)
pd["c"] = 3
print(p.c, hasattr(p, "c"), vars(p))
del pd["a"]
print(hasattr(p, "a"), p.__dict__)
del p.b
print(pd)
p.__dict__.update({"x": 10, "y": 20})
print(p.x, p.y)
p.__dict__.clear()
print(p.__dict__, hasattr(p, "x"))
p.__dict__ = {"n": 5}
print(p.n, p.__dict__, pd)
p.m = 6
print(p.__dict__)
try:
    p.__dict__ = 1
except TypeError as e:
    print("TypeError:", e)
q = P(2)
q.__dict__["a"] = 20
print(q.a, P(3).__dict__)

# unpacking a mappingproxy
print(public({**Base.__dict__}), public({**Derived.__dict__, "w": 0}))

# comparison: like the namespace dict
print(Base.__dict__ == Base.__dict__, Base.__dict__ == Derived.__dict__, Base.__dict__ == dict(Base.__dict__))
print(Base.__dict__ != Base.__dict__, Base.__dict__ == 1)
