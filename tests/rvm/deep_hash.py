from typing import Any

# the hash of a frozenset is computed once (from the hashes kept in its slots): nested
# frozensets are not hashed again; nested tuples are hashed without a depth limit (python
# does not check it)
f = frozenset()
for i in range(20000):
    f = frozenset([f, i])
print(hash(f) == hash(f), len(f))
s = {f}
print(f in s)

# the tuple grows at every step: `t` holds values of several types, it is declared Any
# (the "one name, one type" rule)
t: Any = ()
for i in range(50000):
    t = (t, i)
print(hash(t) == hash(t))
d = {t: 1}
print(d[t])

print(hash(frozenset([1, 2])) == hash(frozenset([2, 1])), hash(((1, 2), (3,))))
print(hash(frozenset([frozenset([1]), frozenset([2])])))
