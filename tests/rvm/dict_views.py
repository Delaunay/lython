# dict.keys() / values() / items() are live views
d = {"a": 1, "b": 2}
k, v, it = d.keys(), d.values(), d.items()
print(k, v, it)
print(type(k).__name__, type(v).__name__, type(it).__name__)
d["c"] = 3
print(len(k), list(k), list(v), list(it))
print("a" in k, 3 in v, ("b", 2) in it, ("b", 3) in it)
print(k == {"a", "b", "c"}, it == {("a", 1), ("b", 2), ("c", 3)}, v == v)
print(sorted(k & {"a", "z"}), sorted(k | ["z"]), sorted(k - {"a"}), sorted(k ^ {"a", "q"}))
print(sorted(it & {("a", 1)}))
print(bool({}.keys()), bool(k))
for key in d.keys():
    print(key, end=" ")
print()
del d["a"]
print(list(k), sorted(d.items()))
print(list(map(lambda p: p[0], d.items())))
