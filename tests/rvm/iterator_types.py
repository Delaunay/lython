# every builtin iterator has its own class, like CPython
from typing import Any
d = {"a": 1, "b": 2, "c": 3}


class Seq:
    def __getitem__(self, i):
        if i < 3:
            return i * 10
        raise IndexError(i)


class SizedSeq(Seq):
    def __len__(self):
        return 3


iterators = [
    iter([1, 2, 3]),
    iter((1, 2, 3)),
    iter("abc"),
    iter("h\xe9llo"),
    iter(b"abc"),
    iter(d),
    iter(d.keys()),
    iter(d.values()),
    iter(d.items()),
    reversed(d),
    reversed(d.keys()),
    reversed(d.values()),
    reversed(d.items()),
    iter({1, 2, 3}),
    iter(frozenset([1, 2, 3])),
    iter(range(3)),
    iter(range(10**20, 10**20 + 3)),
    reversed(range(3)),
    reversed([1, 2, 3]),
    reversed((1, 2, 3)),
    reversed("abc"),
    iter(Seq()),
    iter(SizedSeq()),
    iter(int, 1),
    zip([1], [2]),
    map(abs, [-1]),
    filter(None, [0, 1]),
    enumerate("ab"),
]
for it in iterators:
    cls = type(it)
    hint = it.__length_hint__() if hasattr(it, "__length_hint__") else "-"
    print(cls.__name__, cls is type(it), isinstance(it, cls), repr(it).startswith("<" + cls.__name__ + " object at 0x"),
          it.__iter__() is it, hasattr(cls, "__next__"), hint)

# the classes are shared
print(type(iter([])) is type(iter([1, 2])), type(iter([])) is type(iter(())), type(iter("a")) is type(iter("\xe9")))
print(type(iter({})) is type(iter({1: 2}.keys())), type(iter(set())) is type(iter(frozenset())))
print(isinstance(iter([]), type(iter([1]))), isinstance(iter(()), type(iter([]))))
print(type(reversed(range(3))) is type(iter(range(3))))

# zip, map, filter, enumerate, reversed are classes
for cls in (zip, map, filter, enumerate, reversed):
    print(cls, cls.__name__, type(cls).__name__)
print(isinstance(zip(), zip), isinstance(map(abs, []), map), isinstance(filter(None, []), filter))
print(isinstance(enumerate([]), enumerate), isinstance(reversed((1,)), reversed))
print(isinstance(reversed([1]), reversed), isinstance(reversed(range(3)), reversed))
print(list(enumerate("ab", start=1)), list(enumerate("ab", 5)))

# __next__ and __length_hint__ follow the iteration
it: Any = iter([1, 2, 3])
print(it.__length_hint__(), it.__next__(), next(it), it.__length_hint__())
print(type(it).__next__(it), it.__length_hint__())
try:
    it.__next__()
except StopIteration as e:
    print("StopIteration", e.args)

it: Any = iter("h\xe9llo")
next(it)
print(it.__length_hint__(), next(it), it.__length_hint__())

it: Any = iter(range(10, 0, -3))
print(it.__length_hint__(), next(it), it.__length_hint__(), list(it), it.__length_hint__())
it: Any = iter(range(10**20, 10**20 + 3))
print(it.__length_hint__(), next(it), it.__length_hint__())

it: Any = iter(d.items())
print(it.__length_hint__(), next(it), it.__length_hint__())
it: Any = reversed(d)
print(it.__length_hint__(), next(it), it.__length_hint__())
it: Any = reversed([1, 2, 3])
print(it.__length_hint__(), next(it), it.__length_hint__())
it: Any = iter(SizedSeq())
print(it.__length_hint__(), next(it), it.__length_hint__())
print(iter(Seq()).__length_hint__() is NotImplemented)

# a dict that changed size has no hint
d2 = {1: 1}
it: Any = iter(d2)
d2[2] = 2
print(it.__length_hint__())

# an exhausted list iterator stays exhausted
items = [1]
it: Any = iter(items)
print(list(it), it.__length_hint__())
items.append(2)
print(list(it), it.__length_hint__())

# the iterator classes can not be instantiated
for cls in (type(iter([])), type(iter(d)), type(iter(range(3)))):
    try:
        cls()
    except TypeError as e:
        print("TypeError", e)
