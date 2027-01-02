# A coroutine that is never awaited: the collector finalizes it with a RuntimeWarning (the
# warning goes to sys.stderr, so redirect_stderr captures it), while a generator that started and
# is left suspended is closed by its finalizer without a warning. gc.collect() only queues the
# finalizer: it runs at the next call, inside the redirect
import gc
import io
from contextlib import redirect_stderr


async def never_used():
    return 1


def counting():
    try:
        yield 1
    finally:
        print("closed")


err = io.StringIO()
with redirect_stderr(err):
    c = never_used()
    del c
    gc.collect()
    warnings = 1
text = err.getvalue()
# the warning names the coroutine; python names the statement that dropped the last reference
# (`del c`), here the statement that ran the finalizer (the tracing collector, like pypy), and
# adds a "RuntimeWarning: Enable tracemalloc" note only when tracemalloc is on
print(text.split(":")[0].split("/")[-1], text.split("RuntimeWarning:")[1].split("\n")[0].strip())

# a generator that started and is left suspended: its finalizer closes it, the finally runs, and
# no warning is written
err = io.StringIO()
with redirect_stderr(err):
    g = counting()
    next(g)
    del g
    gc.collect()
    x = 1
print(repr(err.getvalue()))

# one warning per coroutine, however many collections follow
err = io.StringIO()
with redirect_stderr(err):
    c = never_used()
    del c
    gc.collect()
    y = 1
    gc.collect()
    z = 1
print(err.getvalue().count("was never awaited"))