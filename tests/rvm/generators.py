def count(n):
    i = 0
    while i < n:
        yield i
        i += 1

print(list(count(5)), sum(count(101)))

def fib():
    a, b = 0, 1
    while True:
        yield a
        a, b = b, a + b

gen = fib()
print([next(gen) for _ in range(10)])

def chain(*iterables):
    for it in iterables:
        yield from it

print(list(chain([1, 2], "ab", range(2))))

def echo():
    received = []
    while True:
        value = yield len(received)
        if value is None:
            break
        received.append(value)
    return received

g = echo()
print(next(g), g.send("a"), g.send("b"))
try:
    g.send(None)
except StopIteration as e:
    print("returned", e.value)

squares = (x * x for x in range(6))
print(next(squares), list(squares), list(squares))

def take(n, it):
    out = []
    for v in it:
        if len(out) == n:
            break
        out.append(v)
    return out

print(take(5, fib()))

def gen_with_finally():
    try:
        yield 1
        yield 2
    except ZeroDivisionError:
        pass
    finally:
        print("gen cleanup")

for v in gen_with_finally():
    print("got", v)

def pipeline():
    evens = (x for x in count(20) if x % 2 == 0)
    doubled = (x * 2 for x in evens)
    return list(doubled)

print(pipeline())

def closures_in_gen():
    for i in range(3):
        yield lambda: i * 10

print([f() for f in closures_in_gen()])

it = iter([1, 2, 3])
print(next(it), next(it), next(it), next(it, "done"))

def gen_exception():
    yield 1
    raise ValueError("from generator")

try:
    for v in gen_exception():
        print("v", v)
except ValueError as e:
    print("caught", e)

print(sorted(x % 7 for x in range(20)), max(x * (10 - x) for x in range(10)), any(x > 5 for x in range(3)))
print(dict((k, k * k) for k in range(3)), sorted(set(c for c in "hello")))
print(list(zip(count(3), "abc")), list(enumerate(x for x in "xy")))
