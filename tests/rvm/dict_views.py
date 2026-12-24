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

# reversed() of a dict, its views and a mappingproxy
d = {"a": 1, "b": 2, "c": 3}
del d["b"]
d["d"] = 4
print(list(reversed(d)), list(reversed(d.keys())), list(reversed(d.values())), list(reversed(d.items())))
print(list(reversed({})), list(reversed({}.items())))
r = reversed(d.values())
print(next(r))
d["e"] = 5
try:
    next(r)
except RuntimeError as e:
    print("RuntimeError:", e)
class C:
    x = 1
    y = 2
print([k for k in reversed(C.__dict__) if not k.startswith("__")])
try:
    reversed({1, 2})
except TypeError as e:
    print("TypeError:", e)

# view.mapping: a read only live mappingproxy of the dict
d = {"a": 1}
m = d.items().mapping
print(type(m).__name__, m, repr(m), len(m), m["a"], "a" in m)
d["b"] = 2
print(m, m.get("b"), list(m.keys()), list(d.values().mapping.items()))
ks = m.keys()
d["c"] = 3
print(list(ks), m == d, m.copy())
try:
    m["z"] = 0
except TypeError as e:
    print("TypeError:", e)
try:
    d.keys().mapping = {}
except AttributeError as e:
    print("AttributeError:", e)
