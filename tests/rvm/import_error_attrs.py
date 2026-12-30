# ImportError(*args, name=None, path=None): the name, path and msg attributes
e = ImportError("m", name="n", path="p")
print(e.name, e.path, e.msg, e.args, str(e), repr(e))
e2 = ImportError()
print(e2.name, e2.path, e2.msg, e2.args, repr(str(e2)))
e3 = ImportError("a", "b")
print(e3.msg, e3.args, str(e3))
e4 = ModuleNotFoundError("x", name="x")
print(e4.name, e4.path, e4.msg, isinstance(e4, ImportError))
try:
    ImportError(foo=1)
except TypeError as t:
    print(t)
try:
    ValueError(name=1)
except TypeError as t:
    print(t)
e5 = ImportError("z")
e5.name = "3"
e5.msg = "q"
print(e5.name, e5.msg, str(e5), e5.args)


class MyImportError(ImportError):
    def __init__(self, what):
        super().__init__("my " + what, name=what)


e6 = MyImportError("thing")
print(e6, e6.name, e6.path, e6.msg)

# the importer sets name (and path)
try:
    import no_such_mod_xyz
except ImportError as e:
    print(type(e).__name__, e.name, e.path, e.msg)
try:
    import math.sub
except ImportError as e:
    print(type(e).__name__, e.name, e.path, e)
try:
    from math import nope
except ImportError as e:
    print(type(e).__name__, e.name, e.path, e)
try:
    import importpkg.helpers.missing
except ImportError as e:
    print(type(e).__name__, e.name, e.path, e)
try:
    from importpkg import missing_name
except ImportError as e:
    print(type(e).__name__, e.name, e.path.endswith("importpkg/__init__.py"), str(e).endswith("__init__.py)"))
import sys

sys.modules["halted"] = None
try:
    import halted
except ImportError as e:
    print(type(e).__name__, e.name, e.path, e)
del sys.modules["halted"]
try:
    raise ImportError("raised", name="r")
except ImportError as e:
    print(e.name, e.msg, e)
