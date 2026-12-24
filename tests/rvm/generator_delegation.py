# PEP 380: yield from delegates send / throw / close, PEP 479, gi_running / gi_yieldfrom
def sub():
    try:
        x = yield 1
        print("sub got", x)
        while True:
            try:
                y = yield 2
                print("sub got", y)
            except ValueError as e:
                print("sub caught", repr(e))
                yield "recovered"
    except GeneratorExit:
        print("sub GeneratorExit")
        raise
    finally:
        print("sub finally")


def outer():
    try:
        r = yield from sub()
        print("outer got", r)
    except GeneratorExit:
        print("outer GeneratorExit")
        raise
    except KeyError as e:
        print("outer caught", repr(e))
        yield "outer recovered"
    finally:
        print("outer finally")


g = outer()
print(next(g))
print(g.send("a"))
print(g.gi_yieldfrom.__name__)
print(g.throw(ValueError("v")))
print(next(g))
print(g.throw(KeyError("k")))
print(g.gi_yieldfrom)
g.close()
print("closed", g.gi_yieldfrom, g.gi_running)

g = outer()
next(g)
g.close()
print("closed 2")


# the sub generator returns from a throw: the value is the result of yield from
def returner():
    try:
        yield 1
    except ValueError:
        return "from throw"


def wrap():
    r = yield from returner()
    print("wrap got", r)
    yield "after"


g = wrap()
next(g)
print(g.throw(ValueError))
print(list(g))


# user iterator classes with / without throw and close
class Plain:
    def __init__(self):
        self.i = 0

    def __iter__(self):
        return self

    def __next__(self):
        self.i += 1
        if self.i > 3:
            raise StopIteration("plain result")
        return self.i


class Full(Plain):
    def send(self, v):
        print("Full.send", v)
        return self.__next__()

    def throw(self, *args):
        print("Full.throw", [type(a).__name__ for a in args])
        if isinstance(args[0], KeyError):
            raise StopIteration("thrown result")
        return "Full threw"

    def close(self):
        print("Full.close")


def deleg(it):
    r = yield from it
    print("deleg got", r)
    return r


print(list(deleg(Plain())))
g = deleg(Plain())
next(g)
try:
    g.send(5)
except AttributeError as e:
    print("AttributeError", e)
g = deleg(Plain())
next(g)
try:
    g.throw(ValueError("x"))
except ValueError as e:
    print("ValueError", e, g.gi_suspended)
g = deleg(Plain())
next(g)
g.close()
print("Plain closed")

g = deleg(Full())
print(next(g))
print(g.send("s"))
print(g.throw(ValueError("y")))
try:
    g.throw(KeyError("z"))
except StopIteration as e:
    print("stop", e.value)
g = deleg(Full())
next(g)
g.close()
g = deleg(Full())
next(g)
try:
    g.throw(GeneratorExit)
except GeneratorExit:
    print("GeneratorExit out")


class BadClose(Plain):
    def close(self):
        raise TypeError("bad close")


def catch_all(it):
    try:
        yield from it
    except BaseException as e:
        print("catch_all", type(e).__name__, e)
        raise


g = catch_all(BadClose())
next(g)
try:
    g.close()
except TypeError as e:
    print("TypeError", e)


# next() keeps the StopIteration value of a user iterator
it = Plain()
for _ in range(3):
    next(it)
try:
    next(it)
except StopIteration as e:
    print("next value", e.value, e.args)
print(next(it, "default"))


class ValueStop:
    def __iter__(self):
        return self

    def __next__(self):
        raise StopIteration


def ret_none():
    r = yield from ValueStop()
    print("r", r)


print(list(ret_none()))


# PEP 479: StopIteration inside a generator is a RuntimeError
def leaks():
    yield 1
    raise StopIteration("leak")


g = leaks()
next(g)
try:
    next(g)
except RuntimeError as e:
    print("RuntimeError", e, repr(e.__cause__))


def leaks_next():
    yield next(iter([]))


try:
    list(leaks_next())
except RuntimeError as e:
    print("RuntimeError", e, type(e.__cause__).__name__)


def thrown_stop():
    yield 1


g = thrown_stop()
next(g)
try:
    g.throw(StopIteration("t"))
except RuntimeError as e:
    print("RuntimeError", e)


# a subclass of StopIteration too
class MyStop(StopIteration):
    pass


def leaks_sub():
    raise MyStop
    yield


try:
    next(leaks_sub())
except RuntimeError as e:
    print("RuntimeError", e, type(e.__cause__).__name__)


# gi_running and generator already executing
def selfref():
    print("running", me.gi_running)
    try:
        next(me)
    except ValueError as e:
        print("ValueError", e)
    yield 1


me = selfref()
print(me.gi_running, next(me), me.gi_running)


def inner_ref():
    try:
        me2.send(None)
    except ValueError as e:
        print("inner ValueError", e)
    yield "inner"


def outer_ref():
    yield from inner_ref()


me2 = outer_ref()
print(next(me2))


# gi_suspended
def fr():
    yield 1


g = fr()
print(g.gi_suspended, next(g), g.gi_suspended)
list(g)
print(g.gi_suspended, g.gi_running)


# nested delegation: throw / close go to the innermost generator
def level3():
    try:
        yield "l3"
    except ValueError:
        print("l3 caught")
        yield "l3 again"
    finally:
        print("l3 finally")


def level2():
    yield from level3()
    print("l2 resumed")


def level1():
    yield from level2()


g = level1()
print(next(g))
print(g.throw(ValueError()))
print(g.gi_yieldfrom.gi_yieldfrom.__name__)
g.close()

# close of a generator with a sub generator that ignores GeneratorExit
def stubborn():
    try:
        yield 1
    except GeneratorExit:
        yield 2


def holder():
    yield from stubborn()


g = holder()
next(g)
try:
    g.close()
except RuntimeError as e:
    print("RuntimeError", e)

# an exception the sub generator does not handle goes back to the delegating one
def two_args():
    try:
        yield from sub2()
    except Exception as e:
        print("two_args", repr(e))


def sub2():
    yield 1


g = two_args()
next(g)
try:
    g.throw(IndexError("ix"))
except StopIteration:
    print("finished")


# more delegation: builtin iterators, gi_yieldfrom while running, return values
def over_list():
    try:
        r = yield from [1, 2, 3]
        print("r", r)
    except ValueError as e:
        print("caught", e)
        yield "after"


g = over_list()
print(next(g), g.gi_yieldfrom is not None)
print(g.throw(ValueError("v")))
g = over_list()
next(g)
g.close()
print(list(over_list()))


def peek():
    print("inside", outer_gen.gi_yieldfrom is inner_gen, outer_gen.gi_running)
    yield 1


def wrapper():
    yield from inner_gen


inner_gen = peek()
outer_gen = wrapper()
print(next(outer_gen))


def counter(n):
    total = 0
    for i in range(n):
        x = yield i
        if x:
            total += x
    return total


def acc():
    t = yield from counter(3)
    t2 = yield from counter(2)
    return t + t2


g = acc()
out = [next(g)]
try:
    while True:
        out.append(g.send(10))
except StopIteration as e:
    print(out, e.value)


def ge():
    yield from (i * i for i in range(4))


print(list(ge()))


# exception propagates from the sub generator through yield from
def bad():
    yield 1
    raise KeyError("bad")


def pass_through():
    try:
        yield from bad()
    finally:
        print("pass_through finally")


try:
    list(pass_through())
except KeyError as e:
    print("KeyError", e)


# throw into an exhausted delegation
def done_sub():
    return 5
    yield


def d():
    x = yield from done_sub()
    print("x", x)
    yield x


print(list(d()))

# the exception class form
def cls_form():
    try:
        yield from cls_sub()
    except TypeError as e:
        print("cls_form", repr(e))
        yield 2


def cls_sub():
    yield 1


g = cls_form()
next(g)
print(g.throw(TypeError))
