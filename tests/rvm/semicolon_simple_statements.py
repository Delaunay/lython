# every simple statement can be followed by `;` and another statement on the same line
import math; print("import", math.floor(1.5))
import math as m; print("import as", m.floor(2.5))
from math import pi; print("from import", pi > 3)
from math import (floor, ceil); print("from import parens", floor(1.5), ceil(1.5))
from math import floor as fl; print("from import as", fl(3.5))
x = 1; import math; print("after", x)

a = 1; b = [1, 2, 3]; del a; print("del", "a" in globals())
del b[0], b[0],; print("del tuple", b)

g = 0


def set_g():
    global g; g = 5


set_g(); print("global", g)


def outer():
    n = 1

    def inner():
        nonlocal n; n = 2

    inner(); return n


print("nonlocal", outer())


def ret():
    return; print("unreachable")


print("return", ret())


def gen():
    yield; x = yield; print("sent", x); yield [(yield)]


it = gen(); print("yield", next(it), next(it)); print("send", it.send(7)); print(it.send(8))

try:
    try:
        raise ValueError("v"); print("unreachable")
    except ValueError:
        raise; print("unreachable")
except ValueError as e:
    print("reraise", e)

assert True, "m"; print("assert")
for i in range(3):
    if i == 0:
        continue; print("unreachable")
    pass; print("loop", i); break
c = 1; c += 2; print("augassign", c)
d: int = 4; print("annassign", d)
if c: import math; print("inline body", math.floor(9.5)); del c
print("c" in globals())
