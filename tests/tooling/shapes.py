import shadowed
from shadowed import g as helper
from . import rel
import nosuchmod
import sys


def f(a, b=1):
    return a + b


def g():
    f(1)


class Outer:
    class Inner:
        def im(self):
            f(self)


class D(Outer):
    def dm(self):
        return 2


a, b = 1, 2
c = d = 3

if True:
    import shadowed as late

    def uses_late():
        late.f(1)


try:
    import shadowed as in_try
except ImportError:
    pass


def nested():
    def inner():
        f(1)

    return inner