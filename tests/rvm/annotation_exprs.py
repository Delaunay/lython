# annotations are evaluated like the other expressions: any expression python allows, in the
# order python evaluates them
log = []


def note(x):
    log.append(x)
    return x


# parameter and return annotations: when the function is defined, after the defaults
def f(a: (w := int), b: note("b") or str = note("default"), *c: [t for t in (1, 2)],
      d: lambda: 0 = None, **e: int if w else str) -> 1 < 2 < 3:
    return a


print(w, log, f.__annotations__["a"], f.__annotations__["b"], f.__annotations__["c"])
print(f.__annotations__["d"](), f.__annotations__["e"], f.__annotations__["return"], sorted(f.__annotations__))


def gen():
    def inner(x: (yield "annotation")) -> None:
        pass
    yield inner.__annotations__


g = gen()
print(next(g), g.send("sent"))


async def coro():
    async def value():
        return "awaited"

    def inner(x: await value()):
        pass
    return inner.__annotations__


c = coro()
try:
    c.send(None)
except StopIteration as stop:
    print(stop.value)

# module level: the value, the assignment, then the annotation
log.clear()
x: note("annotation") and int = note("value")
y: (z := 5) > 4 > 3
print(log, x, __annotations__["x"], __annotations__["y"], z)
comp: {k: v for k, v in [("a", 1)]} = 0
print(__annotations__["comp"])


# the annotations of attributes and subscripts are evaluated, not recorded; without a value
# the object and the index are evaluated too
class N:
    pass


n = N()
log.clear()
n.a: note("n.a annotation") = note("n.a value")
d = {}
d[note("key")]: note("d annotation") = note("d value")
n.b: note("n.b annotation")
d[note("k2")]: note("d2 annotation")
d[note(1):note(2), note(3)]: note("slice annotation")
print(log, n.a, d, "a" in __annotations__)
try:
    undefined_object.a: int
except NameError as e:
    print("NameError", e)
try:
    n.a: undefined_annotation = 1
except NameError as e:
    print("NameError", e)
try:
    d[undefined_key]: int
except NameError as e:
    print("NameError", e)


# class bodies too
class C:
    log.clear()
    a: note("C.a") = note("C.a value")
    b: (q := "walrus")
    c: [i for i in range(2)]
    n.x: note("C n.x")
    print(log, q)


print(C.__annotations__, C.a)


# function bodies do not evaluate them, but for the operands of a target without a value
def body():
    v: undefined_name = 1
    n.y: undefined_name
    d[note("body key")]: undefined_name
    return v


log.clear()
print(body(), body.__annotations__, log)


def missing():
    d[undefined_key]: int


try:
    missing()
except NameError as e:
    print("NameError", e)


# an annotation of a function body is not evaluated, but a `yield` in it still makes the
# function a generator (python's compiler sees it)
import inspect


def gen():
    x: (yield)
    return 1


def agen():
    x: (yield from iter([1, 2]))


print(inspect.isgeneratorfunction(gen), list(gen()))
print(inspect.isgeneratorfunction(agen), list(agen()))


# the same for an `async def`: an annotation with a `yield` makes it an async generator
import asyncio


async def ag():
    x: (yield)


async def drive():
    print(inspect.isasyncgenfunction(ag), type(ag()).__name__)
    async for value in ag():
        print(value)
    print("done")


asyncio.run(drive())
