l = [3, 1, 2]
l.append(4)
l.extend([5, 6])
l.insert(0, 0)
print(l, len(l), l.pop(), l.pop(0), l)
l.remove(3)
l.sort()
print(l, l.index(4), l.count(1), 2 in l, 9 in l)
l.reverse()
print(l, l[::2], l[1:-1], l[-2:])
l[0] = 100
l[1:3] = [7, 8, 9]
del l[0]
print(l, sorted(l, reverse=True), sorted(["bb", "a", "ccc"], key=len))
m = [[0] * 3 for _ in range(3)]
m[1][1] = 5
print(m, [1, 2] + [3], [0] * 4)
t = (1, 2, 3)
a, b, c = t
print(t, a + b + c, t[1:], t.index(2), t.count(3), (1,), ())
first, *rest = [1, 2, 3, 4]
*init, last = "abcd"
print(first, rest, init, last)
x, (y, z) = 1, (2, 3)
print(x, y, z)
x, y = y, x
print(x, y)
d = {"a": 1, "b": 2}
d["c"] = 3
print(d, d["a"], d.get("z"), d.get("z", 0), "a" in d, len(d))
print(list(d.keys()), list(d.values()), list(d.items()))
del d["a"]
print(d, d.pop("b"), d, d.setdefault("q", 7), d)
d.update({"x": 1}, y=2)
print(d, dict(a=1, b=2), dict([(1, 2), (3, 4)]), {k: v for k, v in [("p", 1)]})
s = {1, 2, 3}
s.add(4)
s.discard(1)
print(sorted(s), 2 in s, sorted(s | {9}), sorted(s & {2, 3, 7}), sorted(s - {2}), sorted(s ^ {3, 5}), set(), {1, 1, 1})
print(sorted({x % 3 for x in range(10)}), [x for x in range(10) if x % 2], list(range(10, 0, -3)))
print(list(enumerate("ab", 1)), list(zip([1, 2, 3], "ab")), list(map(lambda v: v * 2, [1, 2])))
print(list(filter(None, [0, 1, 2, str()])), any([0, 1]), all([1, 0]), list(reversed([1, 2, 3])))
nested = {"k": [1, {"z": (2, 3)}]}
print(nested, nested["k"][1]["z"][0])
print(len(range(0, 10, 3)), range(5)[2], 3 in range(5), list(range(5)[1:3]))
counts = {}
for w in "the cat the dog the end".split():
    counts[w] = counts.get(w, 0) + 1
print(counts, max(counts, key=counts.get))
print([(i, j) for i in range(3) for j in range(i)])
print(dict.fromkeys(["a", "b"], 0), {1: "a"} == {1: "a"}, [1, [2]] == [1, [2]])
