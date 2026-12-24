"""Module docstring: __doc__ of functions, classes and modules."""


def f():
    """Function docstring."""
    return 1


def no_doc():
    return 2


def semicolon():
    "doc"; return 3


def same_line(): "same line doc"; return 4


def multi():
    """First line.

    More lines, kept as written.
    """


def not_first():
    x = 1
    "not a docstring"
    return x


def concatenated():
    "a" "b"


lam = lambda: 0


class C:
    """Class docstring."""

    def m(self):
        """Method docstring."""

    def n(self):
        pass

    @staticmethod
    def s():
        "static doc"

    @classmethod
    def k(cls):
        "class method doc"


class D(C):
    pass


class E(C):
    "E doc"


class Explicit:
    __doc__ = "assigned"


print(__doc__)
print(f.__doc__)
print(no_doc.__doc__)
print(semicolon.__doc__, semicolon())
print(same_line.__doc__, same_line())
print(repr(multi.__doc__))
print(not_first.__doc__, not_first())
print(concatenated.__doc__)
print(lam.__doc__)

print(C.__doc__)
print(C().__doc__)
print(C.m.__doc__)
print(C().m.__doc__)
print(C.n.__doc__)
print(C.s.__doc__, C.k.__doc__, C().k.__doc__)
print(D.__doc__, D().__doc__)
print(E.__doc__, E().__doc__)
print(Explicit.__doc__)

obj = C()
obj.__doc__ = "instance"
print(obj.__doc__, C.__doc__)


def documented(func):
    return func.__doc__


print(documented(f), documented(C.m))


def raw_doc():
    r"""raw \d docstring"""


def bytes_first():
    b"bytes are not a docstring"


print(raw_doc.__doc__, bytes_first.__doc__)
