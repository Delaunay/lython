# ModuleNotFoundError names the first missing package of a dotted import
try:
    import missing
except ImportError as e:
    print('import missing', type(e).__name__, e)
try:
    import missing.sub
except ImportError as e:
    print('import missing.sub', type(e).__name__, e)
try:
    import missing.sub.deep
except ImportError as e:
    print('import missing.sub.deep', type(e).__name__, e)
try:
    from missing.sub import x
except ImportError as e:
    print('from missing.sub import x', type(e).__name__, e)
try:
    import math.sub
except ImportError as e:
    print('import math.sub', type(e).__name__, e)
try:
    import importpkg.missing
except ImportError as e:
    print('import importpkg.missing', type(e).__name__, e)
try:
    import importpkg.sub.missing
except ImportError as e:
    print('import importpkg.sub.missing', type(e).__name__, e)
try:
    import importpkg.helpers.missing
except ImportError as e:
    print('import importpkg.helpers.missing', type(e).__name__, e)
import importpkg.sub.deep
print(importpkg.sub.deep.DEEP)
