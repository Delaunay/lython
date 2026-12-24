# threads awaited by asyncio tasks (lython only, src/rvm/threads.cpp): the tasks of the main VM
# interleave with the workers running on other threads, the event loop is woken up by the
# channels and the threads (LoopInbox, loop.h); the expected output is written by hand
import asyncio
import threads


def doubler(inp, out):
    n = 0
    for v in inp:
        out.send(v * 2)
        n += 1
    out.close()
    return n


def wait_then(go, value):
    # blocks its own thread only
    return go.recv() + value


def feeder(ch, n):
    for i in range(n):
        ch.send(i)
    ch.close()
    return n


def send_range(ch, lo, hi):
    for i in range(lo, hi):
        ch.send(i)
    return hi - lo


def compute(n):
    return sum(i * i for i in range(n))


def fail(x):
    raise ValueError("bad", x)


async def ticker(stop, ticks):
    while not stop.is_set():
        ticks.append(1)
        await asyncio.sleep(0.001)


async def drain(ch):
    total = 0
    while True:
        try:
            total += await ch.recv_async()
        except threads.ChannelClosed:
            return total


async def main():
    # a request / reply conversation with a worker, while a ticker task keeps running
    stop = asyncio.Event()
    ticks = []
    tick = asyncio.create_task(ticker(stop, ticks))
    inp, out = threads.Channel(), threads.Channel()
    worker = threads.spawn(doubler, inp, out)
    replies = []
    for i in range(5):
        await inp.send_async(i)
        replies.append(await out.recv_async())
    inp.close()
    try:
        await out.recv_async()
    except threads.ChannelClosed:
        print("closed by the worker")
    print(replies, await worker.join_async())

    # join_async does not block the loop: the thread waits for a value the loop sends later
    go = threads.Channel()
    t = threads.spawn(wait_then, go, 10)
    joining = asyncio.create_task(t.join_async())
    await asyncio.sleep(0.02)
    print(joining.done(), t.is_alive())
    await go.send_async(5)
    print(await joining, t.is_alive())

    # a bounded channel fed by a thread, drained by tasks: the thread blocks, not the loop
    ch = threads.Channel(3)
    t = threads.spawn(feeder, ch, 200)
    print(await drain(ch), await t.join_async())
    workers = [threads.spawn(compute, n) for n in (10, 100, 1000)]
    print(await asyncio.gather(*(w.join_async() for w in workers)))

    # many tasks receiving from many threads through one channel
    ch = threads.Channel(4)
    senders = [threads.spawn(send_range, ch, i * 100, (i + 1) * 100) for i in range(4)]
    drains = [asyncio.create_task(drain(ch)) for _ in range(3)]
    print(await asyncio.gather(*(s.join_async() for s in senders)))
    ch.close()
    totals = await asyncio.gather(*drains)
    print(sum(totals) == sum(range(400)))

    # the exception of the thread is raised by join_async
    try:
        await threads.spawn(fail, 7).join_async()
    except ValueError as e:
        print("ValueError", e.args)
    try:
        await threads.Thread(compute, args=(1,)).join_async()
    except RuntimeError as e:
        print("RuntimeError", e)

    # a timeout is asyncio's, the thread goes on
    go = threads.Channel()
    t = threads.spawn(wait_then, go, 1)
    try:
        await asyncio.wait_for(t.join_async(), 0.01)
    except TimeoutError:
        print("join timed out", t.is_alive())
    go.send(1)
    print(await t.join_async())

    stop.set()
    await tick
    print(len(ticks) > 1)


if __name__ == "__main__":
    asyncio.run(main())
