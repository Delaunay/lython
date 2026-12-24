# the import statement calls builtins.__import__ when it is replaced
import builtins

orig = builtins.__import__


def hook(name, globals=None, locals=None, fromlist=(), level=0):
    if name.startswith("_"):  # python imports _io while it loads a module
        return orig(name, globals, locals, fromlist, level)
    kind = "None" if locals is None else ("globals" if locals is globals else "dict")
    print("hook", repr(name), type(globals).__name__, kind, fromlist, level)
    return orig(name, globals, locals, fromlist, level)


builtins.__import__ = hook
import math
import importpkg.sub.deep
print(importpkg.__name__)
import importpkg.sub.deep as d
print(d.__name__, d.DEEP)
from importpkg.sub import deep
from importpkg.sub.deep import DEEP as D, DEEP
from importpkg import *
import math as m, importpkg.helpers


def f():
    import math
    from math import sqrt
    return sqrt(4)


print(f())


class C:
    import math


print(C.math is math)
builtins.__import__ = orig

# whatever __import__ returns is bound
builtins.__import__ = lambda *args: 42
import anything
print(anything)
try:
    from anything import x
except ImportError as e:
    print(type(e).__name__, e, e.name, e.path)
builtins.__import__ = orig


class Fake:
    pass


fake = Fake()
fake.b = Fake()
fake.b.c = "leaf"
fake.attr = "value"
builtins.__import__ = lambda name, *args: fake
import a.b.c as abc
from a import attr
builtins.__import__ = orig
print(abc, attr)

# the hook sees the relative imports (level) and may raise
builtins.__import__ = hook
from importpkg import relative_user
builtins.__import__ = orig
print(relative_user.__name__)


def refuse(name, *args):
    raise ImportError("refused " + name, name=name)


builtins.__import__ = refuse
try:
    import json
except ImportError as e:
    print(e, e.name)
builtins.__import__ = orig

# without __import__
del builtins.__import__
try:
    import math
except ImportError as e:
    print(type(e).__name__, e)
builtins.__import__ = orig
import math
print(math.floor(2.5))
