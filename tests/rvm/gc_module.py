# gc: collect, enable / disable, thresholds, is_tracked, get_referents / get_referrers,
# type.__subclasses__ (weak references to the subclasses)
import gc

print(gc.isenabled())
gc.disable()
print(gc.isenabled())
gc.enable()
print(gc.isenabled())
print(type(gc.collect()) is int, type(gc.collect(0)) is int, type(gc.collect(generation=2)) is int)
try:
    gc.collect(3)
except ValueError as e:
    print("ValueError:", e)
count = gc.get_count()
print(type(count) is tuple, len(count), all(type(c) is int for c in count))
print(gc.get_threshold())
gc.set_threshold(1000, 15, 15)
print(gc.get_threshold())
gc.set_threshold(700, 10, 10)
print(gc.get_debug(), gc.DEBUG_LEAK == gc.DEBUG_COLLECTABLE | gc.DEBUG_UNCOLLECTABLE | gc.DEBUG_SAVEALL)
print(gc.garbage, gc.callbacks)
print(len(gc.get_stats()), sorted(gc.get_stats()[0]))
gc.freeze()
gc.unfreeze()
print(gc.get_freeze_count())

# python does not track the objects that can not be part of a cycle
print(gc.is_tracked(0), gc.is_tracked(1.5), gc.is_tracked("a"), gc.is_tracked(b"b"), gc.is_tracked(None))
print(gc.is_tracked([]), gc.is_tracked({}), gc.is_tracked({"a": 1}), gc.is_tracked({"a": []}))


class C:
    pass


print(gc.is_tracked(C()), gc.is_tracked(C), gc.is_tracked(lambda: 0))

# referents and referrers
item = C()
container = [item, 1, "s"]
print(item in gc.get_referents(container), container in gc.get_referrers(item))
d = {"key": item}
print(any(r is d for r in gc.get_referrers(item)))

# cycles are collected


class Node:
    pass


import weakref

a = Node()
b = Node()
a.other = b
b.other = a
ra = weakref.ref(a)
del a, b
gc.collect()
print(ra())

# collection disabled: nothing is collected automatically, gc.collect() still collects
gc.disable()
c = Node()
c.self = c
rc = weakref.ref(c)
del c
for i in range(100000):
    [i]
gc.collect()
print(rc())
gc.enable()

# __subclasses__: the direct subclasses, in definition order, forgotten once collected


class Base:
    pass


class Left(Base):
    pass


class Right(Base):
    pass


class Bottom(Left, Right):
    pass


print(Base.__subclasses__())
print(Left.__subclasses__(), Right.__subclasses__(), Bottom.__subclasses__())
print(type.__subclasses__(Base) == Base.__subclasses__())


def make():
    class Temporary(Base):
        pass

    return Temporary


t = make()
print([c.__name__ for c in Base.__subclasses__()])
del t
gc.collect()
print([c.__name__ for c in Base.__subclasses__()])


class Other:
    pass


Left.__bases__ = (Other,)
print([c.__name__ for c in Base.__subclasses__()], [c.__name__ for c in Other.__subclasses__()])
print(bool in int.__subclasses__())
