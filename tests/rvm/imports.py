# relative imports, from package import submodule, from module import *
import importpkg
from importpkg import helpers, VALUE
from importpkg.sub import deep
from importpkg.base import *
from importpkg.helpers import *

print(importpkg.PKG, VALUE, helpers.double(4), helpers.triple(2))
print(deep.DEEP)
print(public, double(5))
print("_private" in globals(), "triple" in globals())
try:
    from importpkg import missing
except ImportError as e:
    print("ImportError", type(e).__name__)
