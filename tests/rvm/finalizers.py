# __del__ (PEP 442: called once, an object resurrected by its finalizer survives), the close()
# of the suspended generators, the exceptions of the finalizers. The objects are finalized by
# gc.collect() (python finalizes most of them when their last reference goes away: the output
# is the same)
import gc
import io
import sys
import weakref


class A:
    def __init__(self, name):
        self.name = name

    def __del__(self):
        print("del", self.name)


a = A("a")
del a
gc.collect()
print("after a")

# a list of objects (their order: python frees the items of a list from the last one), an
# object referencing another one: the referrer first
names = []


class Item:
    def __del__(self):
        names.append(self.name)


items = [Item() for i in range(3)]
for i, item in enumerate(items):
    item.name = "item %d" % i
del items, item
gc.collect()
print(sorted(names))
outer = A("outer")
outer.inner = A("inner")
del outer
gc.collect()
print("after outer")

# cycles with finalizers are collected (PEP 442)
x = A("x")
y = A("y")
x.other = y
y.other = x
del x, y
gc.collect()
print("after cycle")

# an object stays alive while it is referenced
kept = A("kept")
alias = kept
del kept
gc.collect()
print("alias", alias.name)
del alias
gc.collect()

# resurrection: the finalizer runs once
saved = []


class Phoenix:
    def __del__(self):
        print("phoenix __del__")
        saved.append(self)


p = Phoenix()
del p
gc.collect()
print("resurrected", len(saved), type(saved[0]).__name__)
saved.clear()
gc.collect()
print("not finalized again")

# inherited __del__, a __del__ added to the class later


class B(A):
    pass


b = B("b")
del b
gc.collect()


class Late:
    pass


late = Late()


def late_del(self):
    print("late __del__")


Late.__del__ = late_del
del late
gc.collect()

# a subclass of a builtin type


class Stack(list):
    def __del__(self):
        print("del stack", list(self))


s = Stack([1, 2])
del s
gc.collect()

# the exception of a finalizer is printed on sys.stderr, the program goes on


class Bad:
    def __del__(self):
        raise ValueError("boom in __del__")


err = io.StringIO()
saved_stderr = sys.stderr
sys.stderr = err
bad = Bad()
del bad
gc.collect()
sys.stderr = saved_stderr
lines = err.getvalue().splitlines()
print(lines[0].split(" at ")[0])
print(lines[1])
print(lines[-1])

# the exception of a weak reference callback


def bad_callback(ref):
    raise KeyError("callback")


err = io.StringIO()
sys.stderr = err
target = A("target")
ref = weakref.ref(target, bad_callback)
del target
gc.collect()
sys.stderr = saved_stderr
lines = err.getvalue().splitlines()
print(lines[0].split(" at ")[0])
print(lines[-1])

# __del__ runs before the weak references are cleared
log = []


class Watched:
    def __del__(self):
        log.append("__del__, ref alive: %s" % (watched_ref() is self))


w = Watched()
watched_ref = weakref.ref(w, lambda r: log.append("callback"))
del w
gc.collect()
print(log, watched_ref())

# suspended generators are closed: their finally blocks run


def gen(name):
    try:
        yield 1
        yield 2
    finally:
        print("finally of", name)


g = gen("g")
next(g)
del g
gc.collect()


def gen_with(name):
    class Ctx:
        def __enter__(self):
            return self

        def __exit__(self, *exc):
            print("exit of", name, exc[0].__name__)

    with Ctx():
        yield 1


g = gen_with("with")
next(g)
del g
gc.collect()

# not started or finished generators have nothing to close
g = gen("never started")
del g
g = gen("finished")
print(list(g))
del g
gc.collect()


def stubborn():
    try:
        yield 1
    finally:
        yield 2


err = io.StringIO()
sys.stderr = err
g = stubborn()
next(g)
del g
gc.collect()
sys.stderr = saved_stderr
lines = err.getvalue().splitlines()
print(lines[0].split(" at ")[0])
print(lines[-1])

# the objects still alive at the end of the program are finalized after it
survivor = A("at exit")
print("end")
