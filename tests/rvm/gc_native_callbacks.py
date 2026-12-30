# collections inside the callbacks of native code: the values the natives hold (the keys
# computed so far, the best key, the items of an iterable, the total of sum()) must survive
from typing import Any
N = 10000


def gen(n):
    for i in range(n):
        yield [i, str(i)]


# sorted / list.sort: every key is a new list, the keys made before a collection are kept
s: Any = sorted(range(N), key=lambda x: [-x, str(x)])
print(len(s), s[:3], s[-3:])
words = [str(i) for i in range(N)]
words.sort(key=lambda w: (len(w), [w[::-1]]), reverse=True)
print(words[:3], words[-3:])
print(sorted(gen(N), key=lambda p: [p[1]])[:2])

# min / max with a key: the best key is a fresh object
print(max(range(N), key=lambda x: [x % 1000, str(x)]))
print(min(gen(N), key=lambda p: [p[1][::-1]]))

# sum / any / all over generators of new objects
print(sum(len(p) for p in gen(N)))
print(sum(([i] for i in range(2000)), []) [-3:])
print(any(p[0] < 0 for p in gen(N)), all(p[0] >= 0 for p in gen(N)))

# the containers built from iterators
print(len(list(gen(N))), list(gen(N))[-1])
print(tuple(gen(N))[-1])
print(len(set(p[1] for p in gen(N))), len(frozenset(p[1] for p in gen(N))))
d = dict((p[1], p) for p in gen(N))
print(len(d), d[str(N - 1)])
d = dict(zip((str(i) for i in range(N)), gen(N)))
print(len(d), d["1234"])
print(len(",".join(p[1] for p in gen(N))))

# map / filter callbacks, lazy iterators of generators
print(sum(map(lambda p: len(p[1]), gen(N))))
print(list(map(lambda a, b: [a[0] + b[0]], gen(N), gen(N)))[-1])
print(len(list(filter(lambda p: [p] and p[0] % 2, gen(N)))))
last: Any = None
for t in zip(gen(N), gen(N), map(lambda p: [p], gen(N))):
    last = t
print(last)
for p in map(lambda x: [x] * 3, range(N)):
    last = p
print(last)


# arguments unpacked from a generator, keyword arguments from a temporary dict
def f(*args, **kwargs):
    return len(args), args[-1], sorted(kwargs)


print(f(*gen(N)))
print(f(*gen(10), **{"a": [1], "b": [2]}))


# `in` over an iterator made by __iter__
class Wrap:
    def __iter__(self):
        return map(lambda p: p[1], gen(N))


print(str(N - 1) in Wrap(), "x" in Wrap())

# a keys view with a generator
print(len({str(i): i for i in range(10)}.keys() | (p[1] for p in gen(N))))


# user __lt__ / __eq__ / __hash__ called by sorted, min, set and dict: they allocate
class Key:
    def __init__(self, v):
        self.v = v

    def __lt__(self, other):
        return [self.v, str(self.v)] < [other.v, str(other.v)]

    def __eq__(self, other):
        return [self.v] == [other.v]

    def __hash__(self):
        return hash((self.v % 1000, str(self.v)))

    def __repr__(self):
        return "Key(%d)" % self.v


M = 3000
keys = [Key((i * 7919) % M) for i in range(M)]
s: Any = sorted(keys)
print(s[:2], s[-2:])
print(min(keys), max(keys, key=lambda k: Key(-k.v)))
print(len(set(keys)), len(set(keys + keys)), len(frozenset(k for k in keys)))
d = dict((k, [k.v]) for k in keys + keys)
print(len(d), d[Key(5)])
print({k.v: 1 for k in keys}.keys() == {k.v for k in keys})
