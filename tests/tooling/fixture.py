import mod
import sys


def f(a, b=1):
    return a + b


def g():
    f(1)


def h():
    g()


class C:
    def m(self):
        f(self)


alias = f


def use():
    alias(1)


def rec(n):
    return rec(n - 1)


def apply(fn, x):
    return fn(x)


apply(f, 2)

mod.k()