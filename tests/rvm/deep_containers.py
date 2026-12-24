# The recursive natives (repr / str, ==, <, hash) of containers nested too deeply raise
# RecursionError instead of overflowing the C stack
import copy


def make(n, f):
    x = f(None)
    for _ in range(n):
        x = f(x)
    return x


def attempt(name, op, g, x):
    try:
        g(x)
        print(name, op, "ok")
    except RecursionError as e:
        print(name, op, "RecursionError", e)
    except TypeError as e:
        print(name, op, "TypeError", e)


cases = [
    ("list", lambda x: [x]),
    ("tuple", lambda x: (x,)),
    ("dict", lambda x: {1: x}),
]
for name, f in cases:
    x = make(10000, f)
    y = make(10000, f)
    attempt(name, "repr", repr, x)
    attempt(name, "str", str, x)
    attempt(name, "print", lambda a: print(a), x)
    attempt(name, "f-string", lambda a: f"{a}", x)
    attempt(name, "eq", lambda a: a == y, x)
    attempt(name, "ne", lambda a: a != y, x)
    attempt(name, "lt", lambda a: a < y, x)
    attempt(name, "in", lambda a: a in [y], x)
    attempt(name, "deepcopy", copy.deepcopy, x)
    if name == "list" or name == "dict":
        attempt(name, "hash", hash, x)

# python does not check the depth of the tuple hash (lython: RecursionError), the hash of a
# frozenset is not cached (python: it is, nesting them is linear)
fs = make(300, lambda x: frozenset([x]))
print(len(repr(fs)), fs == make(300, lambda x: frozenset([x])))

# the error is recoverable: the depth counters are back to 0
shallow = make(500, lambda x: [x])
print(len(repr(shallow)), shallow == make(500, lambda x: [x]), [shallow] < [shallow, 1])
t = make(500, lambda x: (x,))
print(hash(t) == hash(make(500, lambda x: (x,))))
d = make(500, lambda x: {"k": x})
print(len(str(d)), d == make(500, lambda x: {"k": x}))
