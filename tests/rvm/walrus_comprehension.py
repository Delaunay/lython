# a walrus inside a comprehension binds in the enclosing scope
xs = [1, 2, 3]
ys = [y := x * 2 for x in xs]
print(ys, y)


def f():
    zs = [z := x + 1 for x in xs if (w := x) > 1]
    return z, w


print(f())


def g():
    total = 0
    pairs = [[(last := a * b) for b in xs] for a in xs]
    return last, pairs[0]


print(g())
print({k: (v := k * 3) for k in xs}, v)
print(sum(s := x for x in xs), s)
