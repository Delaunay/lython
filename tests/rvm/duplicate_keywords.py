# a keyword argument given twice through ** is a TypeError (not the last value)


def f(**kwargs):
    return kwargs


class A:
    def m(self, **kwargs):
        return kwargs

    class Inner:
        def g(**kwargs):
            return kwargs


def make():
    def inner(**kwargs):
        return kwargs

    return inner


def check(fn):
    try:
        print(fn())
    except TypeError as exc:
        print("TypeError:", exc)


# no duplicate: merged in order
check(lambda: f(a=1, **{"b": 2}, c=3, **{"d": 4}))
check(lambda: f(**{"x": 1}, **{"y": 2}))
check(lambda: f(*[], **{}))
check(lambda: {**{"x": 1}, **{"x": 2}})

# duplicates
check(lambda: f(x=1, **{"x": 2}))
check(lambda: f(**{"x": 2}, x=1))
check(lambda: f(**{"x": 2}, **{"y": 1, "x": 3}))
check(lambda: f(a=1, **{"x": 2}, b=3, **{"b": 4}))
check(lambda: f(1, x=1, **{"x": 2}))
check(lambda: f(*[1], x=1, **{"x": 2}))
check(lambda: A().m(x=1, **{"x": 2}))
check(lambda: A.m(A(), x=1, **{"x": 2}))
check(lambda: A.Inner.g(x=1, **{"x": 2}))
check(lambda: make()(x=1, **{"x": 2}))
check(lambda: (lambda **k: k)(x=1, **{"x": 2}))
check(lambda: print(x=1, **{"x": 2}))
check(lambda: len(x=1, **{"x": 2}))
check(lambda: A(x=1, **{"x": 2}))

# not a mapping, not strings
check(lambda: f(**3))
check(lambda: f(x=1, **None))
check(lambda: f(**{"x": 2}, **{1: 3}))
check(lambda: f(**{1: 3}))


# class statement
def cls1():
    class C(x=1, **{"x": 2}):
        pass


def cls2():
    class C(**{"x": 2}, **{"x": 3}):
        pass


def cls3():
    class C(**{1: 2}):
        pass


def cls4():
    class C(**3):
        pass


def cls5():
    class B:
        def __init_subclass__(cls, **kwargs):
            print(cls.__name__, kwargs)

    class C(B, a=1, **{"b": 2}, c=3):
        pass

    return C.__name__


check(cls1)
check(cls2)
check(cls3)
check(cls4)
check(cls5)
