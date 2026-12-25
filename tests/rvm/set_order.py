# sets iterate in python's order: the slots of CPython's set table (open addressing, linear
# probes then perturbation, resized at 3/5 full); the hashes of int, float, str, bytes,
# tuple, frozenset and None are python's (str / bytes: PYTHONHASHSEED=0, the .out is made
# with PYTHONHASHSEED=0 python3.12)
print({3, 1, 2, 100, 9, 17, -5})
print({"b", "a", "c", "hello", "world"})
print({b"x", b"yy", b"zzz"}, {None, 1, (1, 2)}, {1.5, 2.5, 0.25, -1.0})
s = set()
for x in [3, 1, 2, 100, 9, 17, -5]:
    s.add(x)
print(s)
for x in {3, 1, 2, 100, 9, 17, -5}:
    print(x, end=" ")
print()
print([x for x in {"pear", "apple", "fig", "kiwi", "plum"}])

# growth, removals (dummies), pop
s = set(range(50))
print(s)
for i in range(0, 50, 3):
    s.discard(i)
s.add(1000)
s.add(-7)
print(s)
print([s.pop() for _ in range(5)], len(s))
s = {i * 37 % 101 for i in range(40)}
print(s)
print(set("abracadabra"), frozenset("mississippi"))
words = "the quick brown fox jumps over the lazy dog".split()
print(set(words))
print(set({"k1": 1, "k2": 2, "k3": 3, "k4": 4, "k5": 5, "k6": 6}))

# copies and operations
a = {i * 7 for i in range(20)}
b = {i * 5 for i in range(25)}
print(a.copy(), set(a), frozenset(a))
print(a | b)
print(a & b, b & a)
print(a - b, b - a)
print(a ^ b, b ^ a)
print(a.union([1, 2, 3], (4, 5)), a.intersection(range(30)), a.difference(range(30), [133]))
print(a.symmetric_difference(range(10)))
c = set(a)
c |= {500, 501, 502}
print(c)
c &= set(range(0, 600, 2))
print(c)
c -= {0, 14}
print(c)
c ^= {1, 2, 28}
print(c)
c.update([75, 76], [77])
c.intersection_update(range(100), range(50))
print(c)
d = set(range(40))
d.difference_update(range(0, 40, 2))
print(d)
d.symmetric_difference_update({1, 2, 3, 4})
print(d)
print({"x", "y"} | {"z", "w", "v"}, {(1, "a"), (2, "b"), (3, "c")})
s = set()
for w in words:
    s.add(w)
    if len(s) == 5:
        s.discard("quick")
print(s)

# hashes
print(hash("hello"), hash(""), hash("é"), hash("€"), hash("😀"), hash(b"hello"), hash(b""))
print(hash((1, 2)), hash(()), hash((1, "a", (2.5, None))), hash(None))
print(hash(frozenset()), hash(frozenset([1, 2, 3])), hash(frozenset(["a", "b"])))
print({frozenset([1]), frozenset([2, 3]), frozenset()}, {(1,), (1, 2), (2, 1)})
