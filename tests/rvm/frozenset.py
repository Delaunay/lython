# frozenset is immutable and hashable
fs = frozenset([1, 2, 2])
print(fs, type(fs).__name__, 1 in fs, len(fs), frozenset())
print(fs | {3}, sorted({3} | fs), type(fs | {3}).__name__, type({3} | fs).__name__)
print(hash(frozenset([1, 2])) == hash(frozenset([2, 1])))
d = {frozenset([1]): "x"}
print(d[frozenset([1])], fs == {1, 2}, isinstance(fs, frozenset), isinstance({1}, frozenset))
print(fs.union([5]), fs.copy() is fs, fs.issubset({1, 2, 3}))
try:
    fs.add(3)
except AttributeError as e:
    print("AttributeError", e)
g = fs
g |= {9}
print(g, fs)
try:
    hash({1})
except TypeError as e:
    print("TypeError", e)
print({frozenset([1, 2]), frozenset([2, 1])})
