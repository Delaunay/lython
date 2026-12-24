# locals() of a function: python's f_locals (one dict per frame, updated by each call), the
# parameters and locals, then the cell variables and the free variables (sorted by name)
def outer(p, zc):
    n = 1
    b = 2
    a = 3
    zz = 0
    def inner(q):
        w = q
        def deeper():
            return w, zz
        print(list(locals()))
        return n + a + b + zz
    inner(1)
    print(list(locals()))
    def g():
        return zc, p
    print(list(locals()))
outer(0, 1)
def h():
    x = 1
    def k():
        nonlocal x
        print(list(locals()))
        x = 2
    k()
    del x
    k2 = lambda: x
    print(list(locals()))
h()
def f(a, *args, b=1, **kw):
    z = 1
    y = 2
    sq = [z * i for i in range(2)]
    fs = [lambda: y for _ in range(1)]
    g = (args for _ in range(1))
    def h():
        return kw, a
    print(list(locals()))
f(1)
def p():
    x = 1
    l = locals()
    y = 2
    print(l is locals(), list(l))
    del x
    locals()
    print(list(l))
    x = 3
    print(list(locals()))
    def q(): return x
    print(list(locals()))
p()
def gen():
    a = 1
    def c(): return a
    yield list(locals())
    b = 2
    yield list(locals())
print(list(gen()))
def outer():
    v = 1
    def mid():
        def inner():
            return v
        print(list(locals()))
        return inner
    return mid()
outer()


class A:
    def f(self):
        super()
        print(list(locals()))


A().f()


def nonlocal_unbound():
    x = 1

    def k():
        nonlocal x
        before = list(locals())
        del x
        print(before, list(locals()))

    k()


nonlocal_unbound()
