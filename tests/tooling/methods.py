class C:
    def m(self):
        return 1

    def n(self):
        self.m()


c = C()
c.m()
C().m()


class Outer:
    class Inner:
        def im(self):
            return 1

        def outer_im(self):
            return self.im()


o = Outer.Inner()
o.im()


def km():
    def inner():
        return 1

    inner()


def local():
    x = 2
    return x


def parameter(x):
    return x


def loop():
    for x in [1, 2]:
        pass
    return x


def global_x():
    global x
    x = 3
    return x


x = 1


def read_x():
    return x


def outer() -> int:
    x = 2

    def g() -> int:
        nonlocal x
        x = 3
        return x

    return g()


def dflt(a: int = x):
    x = 9
    return a


def glob():
    global x

    def inner():
        return 1

    x = 5
    return x


def for_body(r):
    for i in r:
        x = i
    return x


def with_body(r):
    with r as c:
        x = c
    return x


def walrus():
    if (x := 3) > 1:
        pass
    return x


def try_body():
    try:
        x = 1
    except Exception as e:
        pass
    return x


def if_body(c):
    if c:
        x = 1
    return x


def while_body(c):
    while c:
        x = 1
    return x


def comp():
    return [x for x in [1, 2]]


fn = lambda x: x
after_lambda = x
squares = [x for x in [x]]


def comp_walrus():
    [(x := y) for y in [1]]
    return x


class K:
    x = 4
    y = x

    def m(self):
        return x


def make_class():
    x = C

    class D(x):
        pass

    return D
