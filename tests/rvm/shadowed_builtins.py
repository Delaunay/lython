# a module may define the names of the builtins the lowering uses: a[i], a.b, slices,
# comprehensions, match and assert still mean the operations


def getitem(a, b):
    return "user getitem"


def setitem(a, b, c):
    return "user setitem"


def delitem(a, b):
    return "user delitem"


def getattr(a, b, c=None):
    return "user getattr"


def setattr(a, b, c):
    return "user setattr"


def delattr(a, b):
    return "user delattr"


def slice(*args):
    return "user slice"


def iter(x):
    return "user iter"


def len(x):
    return -1


def hasattr(a, b):
    return False


def isinstance(a, b):
    return False


class AssertionError(Exception):
    pass


list = "not a list"
set = "not a set"


class Point:
    __match_args__ = ("x", "y")

    def __init__(self, x, y):
        self.x = x
        self.y = y


d = {"a": 1}
d["b"] = 2
del d["a"]
print(d, d["b"], getitem(d, "b"))
s = "hello"
print(s[1:3], s[::-1], s[:-1])
p = Point(1, 2)
p.z = 3
del p.z
print(p.x, vars(p))
a, *rest = [1, 2, 3]
print(a, rest, type(rest).__name__)
print([x * 2 for x in range(3)], {x % 2 for x in range(5)}, {k: v for k, v in [(1, 2)]})
print(sum(x for x in (1, 2, 3)))
n = [1, 2]
n[0] += 10
p.x += 5
print(n, p.x)
match [1, 2, 3]:
    case [first, *others]:
        print("seq", first, others)
match {"k": 1}:
    case {"k": v}:
        print("map", v)
match p:
    case Point(x, y):
        print("class", x, y)
match (1, 2):
    case (1, b):
        print("tuple", b)
try:
    assert 1 == 2, "message"
except Exception as e:
    print(type(e).__module__, type(e).__name__, e)
print(len(s), iter(s), getattr(p, "x"), hasattr(p, "x"), isinstance(p, Point))


def local_names(len, iter, list):
    return [c for c in "ab"], len, iter, list, "xyz"[1]


print(local_names(1, 2, 3))
