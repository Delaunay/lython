# globals() and locals()
x = 1
g = globals()
print(g["x"], "x" in g, g is globals())
g["y"] = 5
print(y)
print(locals() is globals())


def f(a, b=2):
    c = a + b
    d = [i for i in range(3)]
    loc = locals()
    return sorted(loc.items())


print(f(1))


def h():
    e = 1

    def inner():
        return e

    return sorted(locals().keys())


print(h())


class K:
    z = 3
    names = sorted(k for k in locals().keys() if not k.startswith("__"))


print(K.names)
