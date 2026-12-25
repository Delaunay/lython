# asyncio: wait, as_completed, timeout / timeout_at, to_thread, run_in_executor,
# iscoroutinefunction and the exception handler of the loop
import asyncio
import functools


async def value_after(delay, value):
    await asyncio.sleep(delay)
    return value


async def fail_after(delay, message):
    await asyncio.sleep(delay)
    raise ValueError(message)


def square(x):
    return x * x


def total(*values, start=0):
    return start + sum(values)


async def agen():
    yield 1


class Thing:
    async def method(self):
        pass

    def plain(self):
        pass


async def show_wait():
    tasks = [asyncio.create_task(value_after(d, d * 10)) for d in (0.03, 0.01, 0.02)]
    done, pending = await asyncio.wait(tasks)
    print("all", sorted(t.result() for t in done), len(pending))

    # the delays are far apart (>= 0.1 s): a slow machine (ThreadSanitizer, CI) still finishes
    # them in order
    tasks = [asyncio.create_task(value_after(d, d * 100)) for d in (0.3, 0.01, 0.2)]
    done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
    print("first", [t.result() for t in done], len(pending))
    done, pending = await asyncio.wait(pending, timeout=0.005)
    print("timeout", len(done), len(pending))
    done, pending = await asyncio.wait(pending)
    print("rest", sorted(t.result() for t in done), len(pending))

    tasks = [asyncio.create_task(value_after(1, "slow")), asyncio.create_task(fail_after(0.01, "boom"))]
    done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_EXCEPTION)
    print("exception", [repr(t.exception()) for t in done], len(pending))
    for t in pending:
        t.cancel()
    await asyncio.wait(pending)
    print([t.cancelled() for t in tasks])

    coro = value_after(0, 1)
    for args, kwargs in [(([],), {}), (([coro],), {}), ((tasks,), {"return_when": "SOMETIMES"}), ((tasks[0],), {})]:
        try:
            await asyncio.wait(*args, **kwargs)
        except (TypeError, ValueError) as e:
            print(type(e).__name__, e)
    coro.close()


async def show_as_completed():
    order = []
    for next_done in asyncio.as_completed([value_after(d, d) for d in (0.15, 0.01, 0.08)]):
        order.append(await next_done)
    print("as_completed", order)

    results = []
    try:
        for next_done in asyncio.as_completed([value_after(0.01, "fast"), value_after(1, "slow")], timeout=0.2):
            results.append(await next_done)
    except TimeoutError:
        print("as_completed timed out", results)
    coro = value_after(0, 1)
    try:
        next(asyncio.as_completed(coro))
    except TypeError as e:
        print("TypeError", e)
    coro.close()


async def show_timeout():
    async with asyncio.timeout(1) as cm:
        await asyncio.sleep(0.001)
    print("not expired", cm.expired(), repr(cm))

    try:
        async with asyncio.timeout(0.01) as cm:
            await asyncio.sleep(1)
            print("not reached")
    except TimeoutError as e:
        print("expired", cm.expired(), repr(cm), type(e.__cause__).__name__)

    loop = asyncio.get_running_loop()
    try:
        async with asyncio.timeout_at(loop.time() + 0.01) as cm:
            await asyncio.sleep(1)
    except TimeoutError:
        print("timeout_at expired", cm.expired())

    async with asyncio.timeout(None) as cm:
        print("when", cm.when())
        cm.reschedule(loop.time() + 1)
        print("rescheduled", cm.when() > loop.time())
        cm.reschedule(None)
        await asyncio.sleep(0.01)
    print("no deadline", cm.expired())

    try:
        async with asyncio.timeout(10) as cm:
            cm.reschedule(loop.time())
            await asyncio.sleep(1)
    except TimeoutError:
        print("rescheduled to now", cm.expired())

    # an inner timeout expires inside an outer one
    try:
        async with asyncio.timeout(1):
            try:
                async with asyncio.timeout(0.01):
                    await asyncio.sleep(1)
            except TimeoutError:
                print("inner expired")
            await asyncio.sleep(0.001)
        print("outer fine")
    except TimeoutError:
        print("outer expired")

    # a task cancelled from outside while in a timeout: not a TimeoutError
    async def guarded():
        async with asyncio.timeout(1):
            await asyncio.sleep(1)

    task = asyncio.create_task(guarded())
    await asyncio.sleep(0.001)
    task.cancel()
    try:
        await task
    except asyncio.CancelledError:
        print("cancelled, not timed out")

    cm = asyncio.timeout(1)
    for action in (lambda: cm.reschedule(1),):
        try:
            action()
        except RuntimeError as e:
            print("RuntimeError", e)
    async with cm:
        pass
    try:
        async with cm:
            pass
    except RuntimeError as e:
        print("RuntimeError", e)
    try:
        cm.reschedule(1)
    except RuntimeError as e:
        print("RuntimeError", e)


async def show_threads():
    print("to_thread", await asyncio.to_thread(square, 12))
    print("to_thread kwargs", await asyncio.to_thread(total, 1, 2, 3, start=10))
    results = await asyncio.gather(*(asyncio.to_thread(square, i) for i in range(5)))
    print("gathered", results)
    loop = asyncio.get_running_loop()
    print("executor", await loop.run_in_executor(None, square, 7))


def show_iscoroutinefunction():
    print(asyncio.iscoroutinefunction(value_after), asyncio.iscoroutinefunction(square),
          asyncio.iscoroutinefunction(agen), asyncio.iscoroutinefunction(Thing().method),
          asyncio.iscoroutinefunction(Thing.method), asyncio.iscoroutinefunction(Thing().plain),
          asyncio.iscoroutinefunction(functools.partial(value_after, 1)),
          asyncio.iscoroutinefunction(lambda: 1), asyncio.iscoroutinefunction(Thing),
          asyncio.iscoroutinefunction(len))


def bad_callback(x):
    raise KeyError(x)


async def show_exception_handler():
    loop = asyncio.get_running_loop()
    seen = []

    def handler(loop_, context):
        seen.append((loop_ is loop, repr(context["exception"]), type(context.get("handle")).__name__,
                     context["message"].startswith("Exception in callback")))

    print(loop.get_exception_handler())
    loop.set_exception_handler(handler)
    print(loop.get_exception_handler() is handler)
    loop.call_soon(bad_callback, "a")
    loop.call_later(0.001, bad_callback, "b")
    await asyncio.sleep(0.01)
    print(seen)

    loop.call_exception_handler({"message": "custom", "exception": RuntimeError("x")})
    print(seen[-1])
    try:
        loop.set_exception_handler(42)
    except TypeError as e:
        print("TypeError", e)

    # a failing handler: the default one reports it (on stderr)
    def failing(loop_, context):
        raise ZeroDivisionError

    loop.set_exception_handler(failing)
    loop.call_soon(bad_callback, "c")
    await asyncio.sleep(0)
    await asyncio.sleep(0)
    loop.set_exception_handler(None)
    # the default handler logs on stderr; the loop goes on
    loop.call_soon(bad_callback, "d")
    await asyncio.sleep(0)
    print("still running")


async def main():
    await show_wait()
    await show_as_completed()
    await show_timeout()
    await show_threads()
    show_iscoroutinefunction()
    await show_exception_handler()


if __name__ == "__main__":
    asyncio.run(main())
