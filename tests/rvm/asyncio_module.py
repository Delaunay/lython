# asyncio: tasks, gather, queues, events, locks, cancellation and timeouts on the event loop
import asyncio


# producer / consumer through a bounded queue
async def producer(name, queue, items):
    for item in items:
        await queue.put((name, item))
        print(f"{name} put {item}")
    await queue.put((name, None))


async def consumer(queue, producers):
    done = 0
    received = []
    while done < producers:
        name, item = await queue.get()
        queue.task_done()
        if item is None:
            done += 1
            continue
        received.append((name, item))
        await asyncio.sleep(0)
    return received


async def pipeline():
    queue = asyncio.Queue(maxsize=2)
    results = await asyncio.gather(
        producer("p1", queue, [1, 2, 3]),
        producer("p2", queue, ["a", "b"]),
        consumer(queue, 2),
    )
    await queue.join()
    print("received", results[2])
    print("empty", queue.empty(), queue.qsize())


asyncio.run(pipeline())


# sleeps of different lengths finish in order of their delays (started out of order, at least
# 0.05 s apart: a slow machine still finishes them in order)
async def sleeper(name, delay, log):
    await asyncio.sleep(delay)
    log.append(name)
    return name


async def ordering():
    log = []
    tasks = [asyncio.create_task(sleeper(n, d, log)) for n, d in [("slow", 0.12), ("fast", 0.01), ("mid", 0.06)]]
    print("gathered", await asyncio.gather(*tasks))
    print("finished", log)
    print(await asyncio.sleep(0, result="zero"), await asyncio.sleep(0.001, "short"))


asyncio.run(ordering())


# sleep(0) interleaves tasks round robin
async def counter(name, n, log):
    for i in range(n):
        log.append(f"{name}{i}")
        await asyncio.sleep(0)


async def interleave():
    log = []
    await asyncio.gather(counter("a", 3, log), counter("b", 2, log), counter("c", 3, log))
    print(" ".join(log))


asyncio.run(interleave())


# exceptions propagate through tasks and gather
async def fails(msg, delay=0):
    await asyncio.sleep(delay)
    raise ValueError(msg)


async def exceptions():
    try:
        await asyncio.gather(sleeper("ok", 0, []), fails("first"))
    except ValueError as e:
        print("gather raised", e)
    results = await asyncio.gather(fails("kept"), sleeper("fine", 0, []), return_exceptions=True)
    print("return_exceptions", [repr(r) for r in results])
    task = asyncio.create_task(fails("in task"))
    try:
        await task
    except ValueError as e:
        print("task raised", e, task.done(), repr(task.exception()))


asyncio.run(exceptions())


# cancellation
async def cancellable(log):
    try:
        await asyncio.sleep(10)
    except asyncio.CancelledError:
        log.append("cleanup")
        raise
    finally:
        log.append("finally")


async def cancelling():
    log = []
    task = asyncio.create_task(cancellable(log))
    await asyncio.sleep(0)
    print("cancel", task.cancel())
    try:
        await task
    except asyncio.CancelledError:
        print("cancelled", task.cancelled(), task.done(), log)
    print("cancel again", task.cancel())

    # cancelling a gather cancels its children
    children = [asyncio.create_task(asyncio.sleep(10)) for _ in range(2)]
    group = asyncio.gather(*children)
    await asyncio.sleep(0)
    group.cancel()
    try:
        await group
    except asyncio.CancelledError:
        print("gather cancelled", [c.cancelled() for c in children])


asyncio.run(cancelling())


# timeouts
async def timeouts():
    try:
        await asyncio.wait_for(asyncio.sleep(10), timeout=0.01)
    except TimeoutError:
        print("timed out")
    print("in time", await asyncio.wait_for(sleeper("quick", 0, []), timeout=1))
    print(asyncio.TimeoutError is TimeoutError)


asyncio.run(timeouts())


# events and locks
async def waiter(event, name, log):
    await event.wait()
    log.append(name)


async def events():
    event = asyncio.Event()
    log = []
    tasks = [asyncio.create_task(waiter(event, n, log)) for n in "xyz"]
    await asyncio.sleep(0)
    print("before set", log, event.is_set())
    event.set()
    await asyncio.gather(*tasks)
    print("after set", log)


asyncio.run(events())


async def critical(lock, name, log):
    async with lock:
        log.append(f"{name} in")
        await asyncio.sleep(0.001)
        log.append(f"{name} out")


async def locks():
    lock = asyncio.Lock()
    log = []
    await asyncio.gather(*(critical(lock, n, log) for n in "abc"))
    print(log)
    print("locked", lock.locked())

    sem = asyncio.Semaphore(2)
    active = 0
    peak = 0

    async def limited(i):
        nonlocal active, peak
        async with sem:
            active += 1
            peak = max(peak, active)
            await asyncio.sleep(0.001)
            active -= 1
        return i

    print(await asyncio.gather(*(limited(i) for i in range(5))), "peak", peak)


asyncio.run(locks())


# task groups
async def task_groups():
    async with asyncio.TaskGroup() as tg:
        t1 = tg.create_task(sleeper("one", 0.01, []))
        t2 = tg.create_task(sleeper("two", 0, []))
    print("group", t1.result(), t2.result())
    try:
        async with asyncio.TaskGroup() as tg:
            tg.create_task(fails("group failure"))
            slow = tg.create_task(asyncio.sleep(10))
    except* ValueError as eg:
        print("except*", [str(e) for e in eg.exceptions], slow.cancelled())


asyncio.run(task_groups())


# async generators and async iteration under the loop
async def ticker(n, delay):
    for i in range(n):
        await asyncio.sleep(delay)
        yield i


async def streams():
    print([i async for i in ticker(4, 0)])
    total = 0
    async for i in ticker(3, 0.001):
        total += i
    print("total", total)


asyncio.run(streams())


# tasks, the current task and the running loop
async def introspection():
    task = asyncio.current_task()
    print(type(task).__name__, task.get_name().startswith("Task-"), task.done())
    loop = asyncio.get_running_loop()
    future = loop.create_future()
    loop.call_soon(future.set_result, "from call_soon")
    print(await future)
    later = loop.create_future()
    loop.call_later(0.001, later.set_result, "from call_later")
    print(await later)
    named = asyncio.create_task(asyncio.sleep(0), name="named")
    print(named.get_name())
    await named
    return "result of main"


print(asyncio.run(introspection()))

try:
    asyncio.run(sleeper("x", 0, []).__await__())
except ValueError as e:
    print("ValueError", str(e)[:24])


async def nested_run():
    coro = sleeper("x", 0, [])
    try:
        asyncio.run(coro)
    except RuntimeError as e:
        print("RuntimeError", e)
    coro.close()


asyncio.run(nested_run())
