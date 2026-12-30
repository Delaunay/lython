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