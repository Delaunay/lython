# namespace packages (PEP 420): directories without __init__.py
import nspkg.mod

print(nspkg.mod.NAME, nspkg.__name__, nspkg.__package__, nspkg.__file__)
print(len(nspkg.__path__), [p.replace("\\", "/").endswith("nspkg") for p in nspkg.__path__])
print("mod" in dir(nspkg), "__path__" in dir(nspkg))

# importing again uses the cached modules
import nspkg
import nspkg.mod as again

print(again is nspkg.mod)

# nested namespace package, relative imports from it
import nspkg.inner.leaf

print(nspkg.inner.leaf.LEAF, nspkg.inner.__package__, nspkg.inner.__file__)
print([p.replace("\\", "/").endswith("nspkg/inner") for p in nspkg.inner.__path__])

# from-imports
from nspkg import regular
from nspkg.inner import leaf
from nspkg.inner.leaf import LEAF

print(regular.REGULAR, leaf is nspkg.inner.leaf, LEAF == leaf.LEAF)
print(regular.__package__, [p.replace("\\", "/").endswith("nspkg/regular") for p in regular.__path__])

# a module or a regular package wins over a directory of the same name
import nspkg.shadow

print(nspkg.shadow.SHADOW, hasattr(nspkg.shadow, "__path__"))
try:
    import nspkg.shadow.hidden
except ImportError as e:
    print(type(e).__name__, e)

# namespace package inside a regular package
import importpkg.nsub.thing

print(importpkg.nsub.thing.THING, importpkg.nsub.__package__, importpkg.nsub.__file__)

# missing modules
try:
    import nspkg.missing
except ImportError as e:
    print(type(e).__name__, e)
try:
    from nspkg import missing
except ImportError as e:
    print(type(e).__name__)
try:
    import nspkg.inner.missing.deeper
except ImportError as e:
    print(type(e).__name__, e)
