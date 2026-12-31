# threads (lython only, src/rvm/threads.cpp): a VM per OS thread, values copied through channels,
# shared memory with atomic operations; the expected output is written by hand
import threads
import time


class WorkError(Exception):
    pass


# workers summing ranges, sending their partial sums through a channel
def partial_sum(lo, hi, results):
    total = 0
    for i in range(lo, hi):
        total += i * i
    results.send((lo, total))
    return total


# a stage of a pipeline: transforms the values of `inp` until it is closed
def stage(inp, out, k):
    n = 0
    for v in inp:
        out.send(v * k + 1)
        n += 1
    out.close()
    return n


# a spinlock in user code: item 0 is the lock, item 1 the counter (plain reads / writes under it)
def spin_increment(buf, n):
    v = buf.cast("q")
    for _ in range(n):
        while threads.atomic_compare_exchange(v, 0, 0, 1) != 0:
            pass
        v[1] = v[1] + 1
        threads.atomic_store(v, 0, 0)
    return n


# a mutex on atomic_wait / atomic_notify (0: unlocked, 1: locked, 2: locked with waiters)
def lock(v):
    c = threads.atomic_compare_exchange(v, 0, 0, 1)
    if c == 0:
        return
    if c != 2:
        c = threads.atomic_exchange(v, 0, 2)
    while c != 0:
        threads.atomic_wait(v, 0, 2)
        c = threads.atomic_exchange(v, 0, 2)


def unlock(v):
    if threads.atomic_sub(v, 0, 1) != 1:
        threads.atomic_store(v, 0, 0)
        threads.atomic_notify(v, 0, 1)


def mutex_increment(buf, n):
    v = buf.cast("i")
    for _ in range(n):
        lock(v)
        v[1] = v[1] + 1
        unlock(v)


def atomic_increment(buf, n):
    v = buf.cast("Q")
    for _ in range(n):
        threads.atomic_add(v, 0, 1)


def fail(x):
    raise WorkError("failed", x)


def fail_builtin():
    return {}["missing"]


def identity():
    return threads.get_ident()


def echo(requests):
    # a channel received through a channel: the reply goes to the sender
    for reply, value in requests:
        reply.send(value)


def fill(view, value):
    for i in range(len(view)):
        view[i] = value + i
    return view.format, view.shape, threads.is_shared(view)


def nested(n):
    return 0 if n == 0 else threads.spawn(nested, n - 1).join() + 1


def wait_for(ch, seconds):
    # a thread that waits for a while: join() with a timeout that expires gives the wait up and
    # the thread finishes on its own
    end = time.time() + seconds
    while time.time() < end:
        pass
    return ch.recv()


def returns_function():
    return fill


def attempt(f, *args, **kwargs):
    try:
        print("ok", f(*args, **kwargs))
    except Exception as e:
        print(type(e).__name__ + ":", e)


if __name__ == "__main__":
    # workers summing ranges
    results = threads.Channel()
    workers = [threads.spawn(partial_sum, i * 1000, (i + 1) * 1000, results) for i in range(4)]
    totals = [w.join() for w in workers]
    received = sorted(results.recv() for _ in workers)
    print(totals == [t for _, t in received], sum(totals) == sum(i * i for i in range(4000)))
    print(received[0], len(results))

    # a pipeline of two threads
    a, b, c = threads.Channel(2), threads.Channel(), threads.Channel()
    s1 = threads.spawn(stage, a, b, 2)
    s2 = threads.spawn(stage, b, c, 10)
    for i in range(8):
        a.send(i)
    a.close()
    print(list(c), s1.join(), s2.join(), c.closed)

    # locks built in user code on shared memory
    buf = threads.shared_buffer(16)
    ws = [threads.spawn(spin_increment, buf, 1500) for _ in range(4)]
    print([w.join() for w in ws], buf.cast("q").tolist())
    buf = threads.shared_buffer(8)
    ws = [threads.spawn(mutex_increment, buf, 1500) for _ in range(4)]
    print([w.join() for w in ws], buf.cast("i").tolist())
    buf = threads.shared_buffer(8)
    ws = [threads.spawn(atomic_increment, buf, 3000) for _ in range(4)]
    for w in ws:
        w.join()
    print(threads.atomic_load(buf.cast("Q"), 0))

    # exceptions cross join
    t = threads.Thread(fail, args=[3], name="failing")
    print(t, t.ident, t.is_alive())
    t.start()
    try:
        t.join()
    except WorkError as e:
        print("WorkError", e.args, type(e) is WorkError)
    print(repr(t), t.traceback.splitlines()[-1])
    attempt(threads.spawn(fail_builtin).join)
    attempt(threads.spawn(returns_function).join)

    # identity, nesting, builtins and named targets
    t = threads.spawn(identity)
    print(t.join() == t.ident, t.ident != threads.get_ident(), t.traceback)
    print(threads.spawn(nested, 3).join())
    print(threads.spawn(len, [1, 2, 3]).join(), threads.spawn("math:floor", 2.5).join(),
          threads.spawn(sorted, {3, 1, 2}, reverse=True).join())
    src = "def main(a, b=1):\n    return a * b\n"
    print(threads.Thread("main", source=src, args=(6,), kwargs={"b": 7}).start().join())
    attempt(threads.Thread("nope", source="x = 1\n").start().join)

    # values are copied, shared memory and channels are shared
    value = {"a": [1, 2.5, (3, None)], 2: {1, 2}, "b": b"x", "ba": bytearray(b"y"),
             "big": 10**30, "c": 1j, "f": frozenset({4}), "e": ..., "t": (True, False)}
    ch = threads.Channel()
    ch.send(value)
    copy = ch.recv()
    print(copy == value, copy is value, copy)
    requests = threads.Channel()
    t = threads.spawn(echo, requests)
    reply = threads.Channel()
    requests.send((reply, 41))
    requests.send((reply, "x"))
    print(reply.recv(), reply.recv())
    requests.close()
    t.join()
    buf = threads.shared_buffer(32)
    print(threads.spawn(fill, buf.cast("i")[2:5], 7).join(), buf.cast("i").tolist())
    print(threads.is_shared(buf), threads.is_shared(buf[1:]), threads.is_shared(memoryview(b"x")))

    attempt(threads.spawn, lambda: 1)
    attempt(threads.spawn, identity, memoryview(b"abc"))
    recursive = [1]
    recursive.append(recursive)
    attempt(threads.spawn, identity, recursive)
    attempt(threads.Channel().send, object())
    attempt(threads.Channel().send, WorkError())

    # channels: timeouts, close, iteration
    ch = threads.Channel(1)
    attempt(ch.recv, 0.01)
    ch.send(1)
    attempt(ch.send, 2, 0.01)
    attempt(lambda: ch.send(2, timeout=0))
    print(ch.recv(timeout=1), len(ch), ch.maxsize, ch.closed, repr(ch))
    ch.send(5)
    ch.close()
    attempt(ch.send, 3)
    print(ch.closed, list(ch), repr(ch))
    attempt(ch.recv)
    attempt(threads.Channel, -1)

    # threads: join timeout, errors
    later = threads.Channel()
    t = threads.spawn(wait_for, later, 0.4)
    print(t.join(0.01), t.is_alive())
    later.send("late")
    # the join whose timeout expired returns None, as CPython's does: the thread is left to finish
    # on its own and is joined by the next join (is_alive() says whether it is done)
    print(t.join(), t.is_alive())
    attempt(threads.Thread(identity).join)
    t = threads.Thread(identity)
    t.start()
    attempt(t.start)
    t.join()

    # atomics: the values wrap to the item, signed or not
    ba = bytearray(16)
    v = memoryview(ba).cast("b")
    print(threads.atomic_add(v, 0, 127), threads.atomic_add(v, 0, 1), threads.atomic_load(v, 0))
    v = memoryview(ba).cast("Q")
    print(threads.atomic_sub(v, 0, 1), threads.atomic_load(v, 0), threads.atomic_or(v, 1, 2**64 + 5),
          threads.atomic_xor(v, 1, 1), threads.atomic_and(v, 1, 6), v[1])
    print(threads.atomic_exchange(v, 1, -1), threads.atomic_compare_exchange(v, 1, -1, 3),
          threads.atomic_compare_exchange(v, 1, 9, 4), v[1], threads.atomic_store(v, 1, 2**64 - 1))
    attempt(threads.atomic_store, memoryview(ba)[1:5].cast("i"), 0, 1)
    attempt(threads.atomic_load, memoryview(ba).cast("d"), 0)
    attempt(threads.atomic_load, memoryview(ba).cast("i"), 4)
    attempt(threads.atomic_store, memoryview(bytes(8)).cast("i"), 0, 1)
    attempt(threads.atomic_load, ba, 0)
    i32 = threads.shared_buffer(8).cast("i")
    print(threads.atomic_wait(i32, 1, 5), threads.atomic_wait(i32, 1, 0, timeout=0.01),
          threads.atomic_notify(i32, 1), threads.atomic_fence())
    print(threads.available, threads.cpu_count() >= 1)
