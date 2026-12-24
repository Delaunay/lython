# contextlib: CPython's module
import asyncio
import contextlib
import io
import sys
from contextlib import (contextmanager, asynccontextmanager, suppress, closing, nullcontext,
                        ExitStack, AsyncExitStack, redirect_stdout, redirect_stderr,
                        AbstractContextManager, AbstractAsyncContextManager, ContextDecorator,
                        aclosing)


# contextmanager
@contextmanager
def tag(name):
    print("<%s>" % name)
    try:
        yield name.upper()
    finally:
        print("</%s>" % name)


with tag("a") as value:
    print("inside", value)

try:
    with tag("b"):
        raise ValueError("boom")
except ValueError as e:
    print("caught", e)


@contextmanager
def swallow():
    try:
        yield
    except KeyError as e:
        print("swallowed", repr(e))


with swallow():
    raise KeyError("k")
print("after swallow")


# the generator must yield once
@contextmanager
def no_yield():
    if False:
        yield


try:
    with no_yield():
        pass
except RuntimeError as e:
    print("RuntimeError", e)


@contextmanager
def two_yields():
    yield
    yield


try:
    with two_yields():
        pass
except RuntimeError as e:
    print("RuntimeError", e)


# as a decorator
@tag("deco")
def decorated(x):
    print("decorated", x)
    return x * 2


print(decorated(21))
print(tag.__name__, tag.__wrapped__.__name__)


# ContextDecorator
class mycontext(ContextDecorator):
    def __enter__(self):
        print("enter mycontext")
        return self

    def __exit__(self, *exc):
        print("exit mycontext", exc[0])
        return False


@mycontext()
def function():
    print("in function")


function()

# suppress
with suppress(ZeroDivisionError):
    1 / 0
print("suppressed")
with suppress(KeyError, IndexError):
    [][1]
print("suppressed again")
try:
    with suppress(KeyError):
        1 / 0
except ZeroDivisionError:
    print("not suppressed")
with suppress():
    pass
try:
    with suppress(ValueError):
        raise ExceptionGroup("eg", [ValueError(1), TypeError(2)])
except ExceptionGroup as eg:
    print("rest", repr(eg.exceptions))


# closing
class Resource:
    def __init__(self, name):
        self.name = name

    def close(self):
        print("close", self.name)


with closing(Resource("r1")) as r:
    print("using", r.name)

# nullcontext
with nullcontext(5) as five:
    print(five)
with nullcontext() as nothing:
    print(nothing)

# ExitStack
with ExitStack() as stack:
    for i in range(3):
        stack.enter_context(tag("s%d" % i))
    stack.callback(print, "callback", 1, sep="|")

    @stack.push
    def exit_hook(exc_type, exc, tb):
        print("exit hook", exc_type)

print("stack done")

with ExitStack() as stack:
    stack.enter_context(tag("kept"))
    moved = stack.pop_all()
print("popped")
moved.close()

try:
    with ExitStack() as stack:
        stack.callback(print, "cleanup on error")
        raise RuntimeError("error in stack")
except RuntimeError as e:
    print("caught", e)


# exceptions raised by the callbacks are chained
def raiser(exc):
    raise exc


try:
    with ExitStack() as stack:
        stack.callback(raiser, KeyError("inner"))
        stack.callback(raiser, ValueError("outer"))
except KeyError as e:
    print(repr(e), repr(e.__context__))

try:
    ExitStack().enter_context(object())
except TypeError as e:
    print(e)

# redirect_stdout / redirect_stderr
buffer = io.StringIO()
with redirect_stdout(buffer):
    print("hidden")
    print("hidden 2")
print(repr(buffer.getvalue()))
errors = io.StringIO()
with redirect_stderr(errors):
    print("to stderr", file=sys.stderr)
print(repr(errors.getvalue()))
print(sys.stdout is sys.__stdout__, sys.stderr is sys.__stderr__)
# nested
a, b = io.StringIO(), io.StringIO()
with redirect_stdout(a):
    print("in a")
    with redirect_stdout(b):
        print("in b")
    print("in a again")
print(repr(a.getvalue()), repr(b.getvalue()))

# the abstract classes
class Manager(AbstractContextManager):
    def __exit__(self, *args):
        return None


with Manager() as m:
    print(type(m).__name__)
print(issubclass(type(tag("x")), AbstractContextManager), isinstance(io.StringIO(), AbstractContextManager))


class NotAManager:
    pass


print(issubclass(NotAManager, AbstractContextManager))


# asynccontextmanager, AsyncExitStack, aclosing
@asynccontextmanager
async def atag(name):
    print("async <%s>" % name)
    try:
        yield name
    finally:
        print("async </%s>" % name)


class AsyncResource:
    async def aclose(self):
        print("aclose")


async def main():
    async with atag("x") as v:
        print("async inside", v)
    try:
        async with atag("y"):
            raise ValueError("async boom")
    except ValueError as e:
        print("caught", e)
    async with AsyncExitStack() as stack:
        await stack.enter_async_context(atag("one"))
        stack.enter_context(tag("sync"))

        async def acallback(x):
            print("async callback", x)

        stack.push_async_callback(acallback, 42)
    async with aclosing(AsyncResource()):
        print("using async resource")
    async with nullcontext(3) as three:
        print("async nullcontext", three)

    @atag("adeco")
    async def adecorated():
        print("in adecorated")

    await adecorated()
    print(isinstance(atag("z"), AbstractAsyncContextManager))


asyncio.run(main())
