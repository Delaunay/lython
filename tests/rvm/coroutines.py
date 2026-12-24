# Coroutines (async def / await) driven by hand: send(), throw(), close()


class Suspend:
    """An awaitable whose __await__ is a generator: yields `value` to the driver."""

    def __init__(self, value):
        self.value = value

    def __await__(self):
        sent = yield self.value
        return ("resumed", self.value, sent)


class IterAwait:
    """__await__ returning a plain iterator"""

    def __await__(self):
        return iter([1, 2, 3])


def run(coro, sends=None):
    """Drive a coroutine to completion, printing what it yields up."""
    sends = list(sends or [])
    value = None
    trace = []
    try:
        while True:
            out = coro.send(value)
            trace.append(out)
            value = sends.pop(0) if sends else None
    except StopIteration as stop:
        return trace, stop.value


async def add(a, b):
    return a + b


async def chain(n):
    total = 0
    for i in range(n):
        total += await add(i, total)
    return total


print(type(add(1, 2)).__name__)
c = add(1, 2)
print(c.__name__, c.__qualname__, c.cr_running, c.cr_await, c.cr_suspended)
print(run(c))
print(run(chain(5)))


async def suspends():
    a = await Suspend("x")
    b = await Suspend("y")
    return a, b


print(run(suspends(), ["sent-x", "sent-y"]))
print(run(suspends()))


async def iter_await():
    return await IterAwait()


print(run(iter_await()))


# cr_await / cr_suspended while suspended
async def inner():
    await Suspend(1)
    return "inner"


async def outer():
    return await inner()


o = outer()
print(o.send(None))
print(type(o.cr_await).__name__, o.cr_suspended, o.cr_running)
try:
    o.send(None)
except StopIteration as e:
    print("done", e.value)
print(o.cr_await, o.cr_suspended)

# reusing a finished coroutine
try:
    o.send(None)
except RuntimeError as e:
    print("RuntimeError", e)


# awaiting a coroutine twice
async def twice():
    c = add(1, 1)
    print(await c)
    await c


try:
    run(twice())
except RuntimeError as e:
    print("RuntimeError", e)


# awaiting things that are not awaitable
async def await_value(v):
    return await v


for bad in [1, None, [1], (x for x in [])]:
    try:
        run(await_value(bad))
    except TypeError as e:
        print("TypeError", e)


class BadAwait:
    def __await__(self):
        return 42


class CoroAwait:
    def __await__(self):
        return add(1, 2)


for bad in [BadAwait(), CoroAwait()]:
    try:
        run(await_value(bad))
    except TypeError as e:
        print("TypeError", e)

# a coroutine is not iterable
try:
    iter(add(1, 2))
except TypeError as e:
    print("TypeError", e)
try:
    next(add(1, 2))
except TypeError as e:
    print("TypeError", e)

# can't send non-None to a just-started coroutine
try:
    add(1, 2).send(1)
except TypeError as e:
    print("TypeError", e)


# exceptions propagate through awaits, with their context
async def fail(msg):
    await Suspend("before failing")
    raise ValueError(msg)


async def middle():
    try:
        return await fail("deep")
    finally:
        print("middle finally")


async def top():
    try:
        await middle()
    except ValueError as e:
        print("caught", repr(e))
        return "recovered"


print(run(top()))


# throw() into a suspended coroutine reaches the innermost await
async def catcher():
    try:
        await Suspend("waiting")
    except KeyError as e:
        print("catcher got", repr(e))
        return "handled"


async def forward():
    return await catcher()


f = forward()
print(f.send(None))
try:
    f.throw(KeyError("k"))
except StopIteration as e:
    print("throw ->", e.value)

# throw() that is not handled
f = forward()
f.send(None)
try:
    f.throw(ValueError("unhandled"))
except ValueError as e:
    print("propagated", e)


# close() runs the finally blocks
async def closing():
    try:
        await Suspend("open")
    finally:
        print("closing finally")


c = closing()
c.send(None)
c.close()
print(c.cr_suspended)

# __await__ of a coroutine: the coroutine_wrapper
c = suspends()
w = c.__await__()
print(type(w).__name__, iter(w) is w)
print(next(w))
print(w.send("a"))
try:
    w.send("b")
except StopIteration as e:
    print("wrapper done", e.value)


# a coroutine awaiting through a user awaitable that delegates to a coroutine
class Delegate:
    def __init__(self, coro):
        self.coro = coro

    def __await__(self):
        return self.coro.__await__()


async def uses_delegate():
    return await Delegate(suspends())


print(run(uses_delegate(), ["d1", "d2"]))


# await in expressions, conditions, arguments, comprehensions
async def value(v):
    return v


async def expressions():
    a = [await value(i) for i in range(3)]
    b = {await value(k): await value(k * 2) for k in "ab"}
    c = (await value(1)) + (await value(2)) * 3
    d = await value(5) if await value(True) else None
    e = max(await value(3), await value(7))
    f = f"{await value('fs')}"
    return a, b, c, d, e, f


print(run(expressions()))


# a coroutine method, a nested async def and a closure
class Account:
    def __init__(self):
        self.balance = 0

    async def deposit(self, n):
        await Suspend(("deposit", n))
        self.balance += n
        return self.balance


async def bank():
    acc = Account()
    total = 0

    async def twice(n):
        nonlocal total
        total += await acc.deposit(n)
        total += await acc.deposit(n)

    await twice(10)
    return acc.balance, total


print(run(bank()))
print(repr(add(1, 2))[:22])
