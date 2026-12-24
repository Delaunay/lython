# pprint: CPython's module
import pprint
from collections import OrderedDict, defaultdict, Counter, deque, ChainMap
from dataclasses import dataclass, field
from types import SimpleNamespace

data = {"name": "lython", "values": list(range(30)), "nested": {"a": [1, 2, {"b": (3, 4)}], "c": "x" * 50},
        "set": {1, 2, 3}, "frozen": frozenset({"z"}), "tuple": (1,), "empty": [], 7: None}
pprint.pprint(data)
pprint.pprint(data, width=40, indent=2)
pprint.pprint(data, depth=1)
pprint.pprint(data, compact=True)
pprint.pprint(data, sort_dicts=False)
pprint.pprint(data, underscore_numbers=True, width=200)
print(pprint.pformat(list(range(100)), compact=True, width=60))
print(pprint.pformat("a long string " * 10, width=40))
print(pprint.pformat(b"some bytes " * 10, width=40))
print(pprint.saferepr(data)[:60])
print(pprint.isreadable(data), pprint.isrecursive(data))
rec = [1, 2]
rec.append(rec)
print(pprint.pformat(rec).split(' with')[0], pprint.isrecursive(rec), pprint.isreadable(rec))
pprint.pprint(OrderedDict([("b", 1), ("a", [2] * 30)]))
dd = defaultdict(list, {"k": list(range(25))})
pprint.pprint(dd)
pprint.pprint(Counter([1, 2, 2, 3, 3, 3] * 5))
pprint.pprint(deque(range(40), maxlen=50))
pprint.pprint(ChainMap({"a": 1}, {"b": list(range(30))}))
pprint.pprint(SimpleNamespace(alpha=list(range(20)), beta="b" * 60))


@dataclass
class Point:
    x: int
    y: int
    tags: list = field(default_factory=list)


pprint.pprint(Point(1, 2, ["t" * 30, "u" * 30]))
pprint.pprint([Point(i, i) for i in range(3)], width=30)
pp = pprint.PrettyPrinter(indent=4, width=50)
pp.pprint({"key": [{"x": i, "y": [i] * 5} for i in range(3)]})
print(pp.pformat((1, 2)))
pprint.pp({"b": 1, "a": 2})
