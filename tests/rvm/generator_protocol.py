# generators: yield from forwards send() and returns the sub generator value, throw(), close()
def sub():
    x = yield 1
    print("sub got", x)
    y = yield 2
    print("sub got", y)
    return "done"


def outer():
    r = yield from sub()
    print("outer got", r)
    yield from [10, 20]
    return r


g = outer()
print(next(g))
print(g.send("a"))
print(g.send("b"))
print(next(g))
try:
    next(g)
except StopIteration as e:
    print("stop", e.value)


def guarded():
    try:
        yield 1
        yield 2
    finally:
        print("cleanup")


g = guarded()
print(next(g))
g.close()
print("closed")


def catcher():
    while True:
        try:
            yield "ready"
        except ValueError as e:
            print("caught", e)


g = catcher()
print(next(g))
print(g.throw(ValueError("bad")))
print(g.throw(ValueError("worse")))
g.close()


def ignorer():
    try:
        yield 1
    except GeneratorExit:
        yield 2


g = ignorer()
next(g)
try:
    g.close()
except RuntimeError as e:
    print("RuntimeError", e)


def unstarted():
    yield 1


g = unstarted()
try:
    g.throw(KeyError("k"))
except KeyError as e:
    print("KeyError", e)
print(list(g))


# a yield as a call argument or an operand (the printer keeps its parentheses)
def echo():
    out = []
    out.append((yield))
    out.append((yield 1) + 10)
    x = (yield from inner()), (yield)
    out.append(x)
    print(out)


def inner():
    v = yield "inner"
    return v * 2


g = echo()
print(next(g), g.send("a"), g.send(5), g.send(3))
try:
    g.send("b")
except StopIteration:
    print("stopped")
