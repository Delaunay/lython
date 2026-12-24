# warnings: CPython's module (python code, no _warnings)
import io
import os
import sys
import warnings
from contextlib import redirect_stderr


def where(w):
    return "%s:%d" % (os.path.basename(w.filename), w.lineno)


# catch_warnings(record=True)
with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("always")
    warnings.warn("first")
    warnings.warn("second", DeprecationWarning)
    warnings.warn(RuntimeWarning("an instance"))
    warnings.warn("bytes", category=BytesWarning, stacklevel=1)
for w in caught:
    print(where(w), w.category.__name__, str(w.message), type(w.message).__name__)


# stacklevel: the caller's line
def deprecated():
    warnings.warn("deprecated() is deprecated", DeprecationWarning, stacklevel=2)


with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("always")
    deprecated()  # this line
print([where(w) for w in caught])

# the default output: sys.stderr, python's format
err = io.StringIO()
with redirect_stderr(err):
    warnings.warn_explicit("explicit message", UserWarning, "somefile.py", 12)
    warnings.showwarning("shown", FutureWarning, "other.py", 3, line="  the line  ")
print(repr(err.getvalue()))
print(repr(warnings.formatwarning("msg", SyntaxWarning, "f.py", 7, "x = 1")))

# the filters
with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("ignore")
    warnings.warn("ignored")
    warnings.simplefilter("always", UserWarning)
    warnings.warn("shown 1")
    warnings.warn("shown 1")
    warnings.warn("ignored", RuntimeWarning)
print([str(w.message) for w in caught])

with warnings.catch_warnings(record=True) as caught:
    warnings.resetwarnings()
    warnings.filterwarnings("ignore", message="skip.*")
    warnings.filterwarnings("always", category=UserWarning)
    warnings.warn("skip me")
    warnings.warn("keep me")
    warnings.warn("keep me")
print([str(w.message) for w in caught])

# "once" / "default" / "module"
with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("once")
    for i in range(3):
        warnings.warn("repeated")
    warnings.warn("other")
print([str(w.message) for w in caught])


def warn_in_loop():
    for i in range(3):
        warnings.warn("loop default")


with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("default")
    warn_in_loop()
    warn_in_loop()
print(len(caught))

# "error": the warning is raised
with warnings.catch_warnings():
    warnings.simplefilter("error")
    try:
        warnings.warn("now an error", RuntimeWarning)
    except RuntimeWarning as e:
        print("raised", repr(e))
    try:
        warnings.warn("user error")
    except UserWarning as e:
        print("raised", repr(e))

# the filters are restored by catch_warnings
before = list(warnings.filters)
with warnings.catch_warnings():
    warnings.simplefilter("error")
    print(warnings.filters[0][0])
print(warnings.filters == before)

# invalid arguments
try:
    warnings.simplefilter("bad action")
except AssertionError as e:
    print("AssertionError", e)
try:
    warnings.warn("x", int)
except TypeError as e:
    print("TypeError", e)
try:
    warnings.filterwarnings("ignore", category=3)
except AssertionError as e:
    print("AssertionError", e)

# the categories
print(issubclass(UserWarning, Warning), issubclass(ResourceWarning, Warning))
print(issubclass(DeprecationWarning, Warning), issubclass(Warning, Exception))
print(warnings.WarningMessage("m", UserWarning, "f.py", 1))

# a custom showwarning
log = []


def collect(message, category, filename, lineno, file=None, line=None):
    log.append((str(message), category.__name__))


with warnings.catch_warnings():
    warnings.simplefilter("always")
    warnings.showwarning = collect
    warnings.warn("collected")
print(log)

# the default filters: DeprecationWarning is shown in __main__, ignored elsewhere
err = io.StringIO()
with redirect_stderr(err):
    warnings.warn("in main", DeprecationWarning)
print(err.getvalue().count("DeprecationWarning: in main"))
print(warnings.filters[:2] if not sys.warnoptions else None)

# _deprecated / the deprecated helpers
with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("always")
    warnings._deprecated("thing", remove=(3, 99))
print(str(caught[0].message))

# the warnings of the VM and of the frozen modules
import collections.abc
import typing

with warnings.catch_warnings(record=True) as caught:
    warnings.simplefilter("always")
    print(bool(NotImplemented), not NotImplemented)
    print(isinstance(b"", collections.abc.ByteString), isinstance(b"", typing.ByteString))
    Movie = typing.TypedDict("Movie", name=str, year=int)
for w in caught:
    print(where(w), w.category.__name__, w.message)
