# async for, async with, async generators (PEP 525), async comprehensions, aiter / anext,
# driven by hand (no event loop)


class Tick:
    """An awaitable yielding one value up to the driver"""

    def __init__(self, label):
        self.label = label

    def __await__(self):
        yield self.label


def run(coro):
    trace = []
    try:
        while True:
            trace.append(coro.send(None))
    except StopIteration as stop:
        return trace, stop.value


# an async iterator class
class Countdown:
    def __init__(self, n):
        self.n = n

    def __aiter__(self):
        return self

    async def __anext__(self):
        if self.n <= 0:
            raise StopAsyncIteration
        await Tick(f"tick{self.n}")
        self.n -= 1
        return self.n


async def loop_class():
    out = []
    async for v in Countdown(3):
        out.append(v)
    else:
        out.append("else")
    return out


print(run(loop_class()))


# break, continue, return in async for; the else clause
async def loop_control():
    out = []
    async for v in Countdown(6):
        if v == 4:
            continue
        if v == 1:
            break
        out.append(v)
    else:
        out.append("not reached")
    async for v in Countdown(2):
        if v == 0:
            return out + ["returned"]


print(run(loop_control()))


# async generators
async def agen(n):
    for i in range(n):
        await Tick(("agen", i))
        yield i * 10


ag = agen(2)
print(type(ag).__name__, ag.__name__, ag.ag_running, ag.ag_await)
print(ag.__aiter__() is ag)


async def collect(ait):
    return [v async for v in ait]


print(run(collect(agen(3))))


# async generator with tuple targets, nested loops and filters
async def pairs():
    for i in range(3):
        yield i, chr(97 + i)


async def comprehensions():
    a = [str(k) + v async for k, v in pairs()]
    b = {v: k async for k, v in pairs() if k != 1}
    c = {k async for k, _ in pairs()}
    d = [(x, y) async for x, _ in pairs() for y in range(x)]
    gen = (v * 2 async for v in agen(2))
    e = [v async for v in gen]
    return a, b, c, d, e, type(gen).__name__


print(run(comprehensions()))

# asend / athrow / aclose step by step
async def echo():
    received = []
    try:
        while True:
            try:
                v = yield len(received)
                received.append(v)
            except KeyError as e:
                print("echo caught", repr(e))
                yield "recovered"
    finally:
        print("echo finally", received)


async def drive_echo():
    g = echo()
    print("first", await g.__anext__())
    print("asend", await g.asend("a"))
    print("asend", await g.asend("b"))
    print("athrow", await g.athrow(KeyError("k")))
    print("anext", await anext(g))
    await g.aclose()
    try:
        await g.asend("late")
    except StopAsyncIteration:
        print("closed: StopAsyncIteration")
    await g.aclose()


print(run(drive_echo()))

# asend awaitable driven by hand
g = agen(2)
a = g.asend(None)
print(type(a).__name__)
print(a.send(None))
try:
    a.send(None)
except StopIteration as e:
    print("asend done", e.value)
try:
    a.send(None)
except RuntimeError as e:
    print("RuntimeError", e)


# exhausted async generator
async def exhaust():
    g = agen(1)
    print(await anext(g))
    try:
        await anext(g)
    except StopAsyncIteration:
        print("StopAsyncIteration")
    print(await anext(g, "default"))
    print(await anext(Countdown(0), "empty"))


print(run(exhaust()))


# return / StopAsyncIteration inside an async generator
async def stops():
    yield 1
    raise StopAsyncIteration


async def drive_stops():
    try:
        async for v in stops():
            print("got", v)
    except RuntimeError as e:
        print("RuntimeError", e, type(e.__cause__).__name__)


run(drive_stops())


# an exception inside an async generator propagates to async for
async def faulty():
    yield 1
    await Tick("before error")
    raise ValueError("in generator")


async def drive_faulty():
    out = []
    try:
        async for v in faulty():
            out.append(v)
    except ValueError as e:
        out.append(str(e))
    return out


print(run(drive_faulty()))

# athrow that is not handled, aclose ignoring GeneratorExit
async def stubborn():
    while True:
        try:
            yield "x"
        except GeneratorExit:
            yield "refuse"


async def drive_stubborn():
    g = stubborn()
    await anext(g)
    try:
        await g.aclose()
    except RuntimeError as e:
        print("RuntimeError", e)
    g2 = agen(3)
    await anext(g2)
    try:
        await g2.athrow(ValueError("thrown"))
    except ValueError as e:
        print("athrow propagated", e)


run(drive_stubborn())


# async with
class Resource:
    def __init__(self, name, swallow=False):
        self.name = name
        self.swallow = swallow

    async def __aenter__(self):
        await Tick(f"enter {self.name}")
        print("enter", self.name)
        return self.name.upper()

    async def __aexit__(self, et, exc, tb):
        await Tick(f"exit {self.name}")
        print("exit", self.name, et.__name__ if et else None, exc, tb is not None)
        return self.swallow


async def with_statements():
    async with Resource("a") as a, Resource("b") as b:
        print("body", a, b)
    async with Resource("swallow", swallow=True):
        raise KeyError("swallowed")
    try:
        async with Resource("propagate"):
            raise ValueError("propagates")
    except ValueError as e:
        print("caught", e)
    for i in range(3):
        async with Resource(f"loop{i}"):
            if i == 0:
                continue
            if i == 1:
                break
    async with Resource("ret"):
        return "returned from async with"


print(run(with_statements()))


# async with on objects that do not support it
async def bad_with(obj):
    async with obj:
        pass


for bad in [1, Countdown(1)]:
    try:
        run(bad_with(bad))
    except TypeError as e:
        print(type(e).__name__, e)


# async for on objects that do not support it
class NoAnext:
    def __aiter__(self):
        return self


class BadAnext:
    def __aiter__(self):
        return self

    def __anext__(self):
        return 1


async def bad_for(obj):
    async for _ in obj:
        pass


for bad in [[1, 2], NoAnext(), BadAnext()]:
    try:
        run(bad_for(bad))
    except TypeError as e:
        print("TypeError", e)

# aiter / anext errors
try:
    aiter([1])
except TypeError as e:
    print("TypeError", e)
try:
    anext([1])
except TypeError as e:
    print("TypeError", e)
print(aiter(Countdown(1)).n)


# an async generator used as an async context manager helper
async def managed(log):
    log.append("setup")
    try:
        yield "resource"
    finally:
        log.append("teardown")


class AsyncContext:
    def __init__(self, gen):
        self.gen = gen

    async def __aenter__(self):
        return await anext(self.gen)

    async def __aexit__(self, *exc):
        try:
            await anext(self.gen)
        except StopAsyncIteration:
            return False


async def use_managed():
    log = []
    async with AsyncContext(managed(log)) as r:
        log.append(r)
    return log


print(run(use_managed()))
