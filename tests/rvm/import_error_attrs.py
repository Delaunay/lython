# ImportError(*args, name=None, path=None): the name, path and msg attributes
e = ImportError("m", name="n", path="p")
print(e.name, e.path, e.msg, e.args, str(e), repr(e))
e = ImportError()
print(e.name, e.path, e.msg, e.args, repr(str(e)))
e = ImportError("a", "b")
print(e.msg, e.args, str(e))
e = ModuleNotFoundError("x", name="x")
print(e.name, e.path, e.msg, isinstance(e, ImportError))
try:
    ImportError(foo=1)
except TypeError as t:
    print(t)
try:
    ValueError(name=1)
except TypeError as t:
    print(t)
e = ImportError("z")
e.name = 3
e.msg = "q"
print(e.name, e.msg, str(e), e.args)


class MyImportError(ImportError):
    def __init__(self, what):
        super().__init__("my " + what, name=what)


e = MyImportError("thing")
print(e, e.name, e.path, e.msg)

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
