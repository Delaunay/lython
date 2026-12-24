# threads.Channel awaited by the tasks of one VM (lython only, src/rvm/threads.cpp): recv_async /
# send_async wait without blocking the event loop (also in a build without threads: WebAssembly);
# the expected output is written by hand
import asyncio
import threads


async def producer(ch, name, n, log):
    for i in range(n):
        await ch.send_async((name, i))
        log.append(f"{name} sent {i}")
    return name


async def consumer(ch, log):
    got = []
    while True:
        try:
            value = await ch.recv_async()
        except threads.ChannelClosed:
            return got
        log.append(f"got {value}")
        got.append(value)


async def ticker(stop, ticks):
    while not stop.is_set():
        ticks.append(len(ticks))
        await asyncio.sleep(0)


async def main():
    # a bounded channel between two tasks: the producer waits for room
    log = []
    ch = threads.Channel(1)
    consuming = asyncio.create_task(consumer(ch, log))
    print(await producer(ch, "p", 4, log))
    ch.close()
    print(await consuming)
    print(log)

    # many producers and consumers on one channel, and a ticker running meanwhile
    ch = threads.Channel(2)
    stop = asyncio.Event()
    ticks = []
    tick = asyncio.create_task(ticker(stop, ticks))
    log = []
    consumers = [asyncio.create_task(consumer(ch, log)) for _ in range(3)]
    print(await asyncio.gather(*(producer(ch, name, 5, log) for name in "abc")))
    ch.close()
    received = [v for c in consumers for v in await c]
    print(len(received), sorted(received) == sorted((n, i) for n in "abc" for i in range(5)))
    stop.set()
    await tick
    print(len(ticks) > 0)

    # a timeout is asyncio's: the waiting task is cancelled, the channel is still usable
    ch = threads.Channel()
    try:
        await asyncio.wait_for(ch.recv_async(), 0.01)
    except TimeoutError:
        print("recv timed out", len(ch))
    full = threads.Channel(1)
    await full.send_async("first")
    try:
        await asyncio.wait_for(full.send_async("second"), 0.01)
    except TimeoutError:
        print("send timed out", len(full), full.recv())
    waiting = asyncio.create_task(ch.recv_async())
    await asyncio.sleep(0)
    ch.send({"a": [1, 2]})  # the blocking send of a task: the channel is not bounded
    value = await waiting
    print(value)

    # a cancelled receiver loses no value
    first = asyncio.create_task(ch.recv_async())
    second = asyncio.create_task(ch.recv_async())
    await asyncio.sleep(0)
    first.cancel()
    ch.send("kept")
    print(await second, first.cancelled())

    # closing wakes up the waiting tasks
    waiting = [asyncio.create_task(ch.recv_async()) for _ in range(2)]
    await asyncio.sleep(0)
    ch.close()
    for result in await asyncio.gather(*waiting, return_exceptions=True):
        print(type(result).__name__, result)
    try:
        await ch.send_async(1)
    except threads.ChannelClosed as e:
        print("ChannelClosed", e)

    # values are copied
    data = [1, [2, 3]]
    ch = threads.Channel()
    await ch.send_async(data)
    copy = await ch.recv_async()
    print(copy == data, copy is data)
    try:
        await ch.send_async(object())
    except TypeError as e:
        print("TypeError")


asyncio.run(main())
