# changing a dict or a set while iterating it
from typing import Any
d = {1: 1, 2: 2}
try:
    for k in d:
        d[k + 10] = 0
except RuntimeError as e:
    print("RuntimeError", e)
s = {1, 2}
try:
    for x in s:
        s.add(x + 10)
except RuntimeError as e:
    print("RuntimeError", e)
for k in d.keys():
    d[k] = 5
print(sorted(d.items()))

# the size is recorded when the iterator is created, not at the first next()
d = {1: 1}
it: Any = iter(d)
d[2] = 2
try:
    next(it)
except RuntimeError as e:
    print("RuntimeError", e)
s = {1}
it = iter(s)
s.add(2)
try:
    next(it)
except RuntimeError as e:
    print("RuntimeError", e)
for view in [d.keys(), d.values(), d.items()]:
    it = iter(view)
    del d[2]
    try:
        next(it)
    except RuntimeError as e:
        print("RuntimeError", e)
    d[2] = 2
it = iter(d)
d[3] = 3
del d[3]
print(list(it))
