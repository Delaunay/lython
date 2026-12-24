# __import__, importlib and the live sys.modules / sys.path
# (__import__ returns the top level package without a fromlist)
import sys

# the top level package
m = __import__("importpkg.sub.deep")
print(m.__name__, m.sub.deep.DEEP)
m = __import__("importpkg.sub.deep", globals(), None, ["DEEP"])
print(m.__name__, m.DEEP)
m = __import__("importpkg", fromlist=["helpers", "sub", "missing_name"])
print(m.__name__, m.sub.__name__, hasattr(m, "missing_name"))
print(__import__("math").sqrt(16), __import__("math", level=0) is sys.modules["math"])
for args, kwargs in [(("",), {}), ((1,), {}), (("x",), {"level": -1})]:
    try:
        __import__(*args, **kwargs)
    except (ValueError, TypeError) as e:
        print(type(e).__name__, e)

# importlib.import_module returns the module itself, relative to a package
import importlib

print(importlib.import_module("importpkg.sub.deep").__name__)
print(importlib.import_module(".helpers", "importpkg").__name__)
print(importlib.import_module("..base", "importpkg.sub").__name__)
try:
    importlib.import_module(".x")
except TypeError as e:
    print(e)
try:
    importlib.import_module("no_such_module_here")
except ModuleNotFoundError as e:
    print(e)

# the modules made from files know their file
import importpkg
import importpkg.helpers

print(importpkg.__file__.endswith("__init__.py"), importpkg.helpers.__file__.endswith("helpers.py"))
print(type(importpkg.__builtins__), importpkg.__builtins__ is __builtins__.__dict__)
print(repr(importpkg.helpers).startswith("<module 'importpkg.helpers' from '"))
print(repr(sys), repr(__builtins__), repr(importlib.import_module("math")))
print(importpkg.__dict__ is vars(importpkg), "double" in importpkg.helpers.__dict__)

# sys.modules is the cache of the importer
fake = type(sys)("fake")
fake.answer = 42
print(fake, fake.__doc__, type(sys)("documented", "doc").__doc__)
sys.modules["fake"] = fake
import fake as f2

print(f2 is fake, f2.answer)
from fake import answer

print(answer)
sys.modules["fake"] = "not a module"
import fake

print(fake)
del sys.modules["fake"]
try:
    import fake
except ModuleNotFoundError as e:
    print(e)
sys.modules["fake"] = None
try:
    import fake
except ModuleNotFoundError as e:
    print(e)

# deleting a module from sys.modules imports it again
old = importpkg.helpers
del sys.modules["importpkg.helpers"]
new = importlib.import_module("importpkg.helpers")
print(new is old, new is importpkg.helpers, new.double(4))
print(importlib.reload(new) is new, new.triple(2))
try:
    importlib.reload(3)
except TypeError as e:
    print(e)

# sys.path is the list the importer searches
saved = sys.path
sys.path = []
try:
    import nspkg
except ModuleNotFoundError as e:
    print(e)
sys.path = saved
import nspkg

print(nspkg.__name__, nspkg.__file__)
sys.path.insert(0, "a directory that does not exist")
import nspkg.mod

print(nspkg.mod.__name__)

# the builtins module
import builtins

print(builtins is __builtins__, builtins.len is len, builtins.__name__)
builtins.my_global = "from builtins"
print(my_global)
del builtins.my_global
