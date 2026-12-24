# The TypeError messages of a call whose arguments do not match the parameters (python 3.12)


def check(f, *args, **kwargs):
    try:
        f(*args, **kwargs)
        print("ok")
    except TypeError as e:
        print(e)


def f(a, b):
    pass


def g(a, b, c, d=4):
    pass


def kw(a, *, k, m=1, n):
    pass


def po(a, b, /, c):
    pass


def po_kw(a, /, b, **kwargs):
    return kwargs


def star(a, *args, k):
    pass


def defaults(a, b=1, c=2):
    pass


def none():
    pass


def one(a):
    pass


# missing positional arguments: counted, quoted and joined like python
check(f, 1)
check(f)
check(g)
check(g, 1)
check(g, 1, d=2)
check(g, c=1)
check(one)
# missing keyword-only arguments
check(kw, 1)
check(kw, 1, k=1)
check(kw, 1, n=1)
check(star, 1, 2, 3)
# missing positional arguments are reported before the keyword-only ones
check(kw)

# too many positional arguments
check(f, 1, 2, 3)
check(none, 1)
check(none, 1, 2)
check(one, 1, 2)
check(defaults, 1, 2, 3, 4)
check(defaults)
check(kw, 1, 2, k=1, n=2)
check(kw, 1, 2, k=1)
check(kw, 1, 2)
check(po, 1, 2, 3, 4)

# keywords
check(f, 1, 2, z=3)
check(f, 1, b=2, z=3)
check(f, 1, a=2)
check(f, 1, 2, 3, z=4)
check(po, a=1, b=2, c=3)
check(po, 1, b=2, c=3)
check(po, 1, 2, a=1, b=2, c=3)
check(po, 1, 2, 3, z=1)
print(po_kw(1, a=2, b=3))
check(po_kw, a=2, b=3)
check(f, 1, **{"b": 2, "a b": 3})


# qualified names
class C:
    def m(self, a):
        pass

    @staticmethod
    def s(a):
        pass

    @classmethod
    def c(cls, a):
        pass

    class Inner:
        def m(self):
            pass


def outer():
    def inner(a, *, b):
        pass

    return inner


check(C().m)
check(C().m, 1, 2)
check(C.m, C())
check(C.s)
check(C.c, 1, 2)
check(C.Inner().m, 1)
check(outer())
check(outer(), 1)
check(lambda x: x)
check(lambda: 0, 1)
check(C, 1)


class D:
    def __init__(self, a, b):
        pass


check(D)
check(D, 1, 2, 3)

# an assigned __qualname__ names the function in the messages
f.__qualname__ = "renamed"
check(f)


def gen(a):
    yield a


check(gen)
check(gen, 1, 2)
