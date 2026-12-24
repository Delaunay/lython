# List, set and dict comprehensions are inlined in the enclosing scope (PEP 709, python 3.12)


def frames(exc):
    out = []
    t = exc.__traceback__
    while t is not None:
        out.append((t.tb_frame.f_code.co_name, t.tb_lineno))
        t = t.tb_next
    return out


# the iteration variables do not leak, the shadowed ones are restored
def isolation():
    x = "outer"
    print([x for x in range(3)], x)
    print({x for x in range(3)}, x)
    print({x: x for x in range(3)}, x)
    print([x for x in range(2) for x in "ab"], x)
    try:
        [1 // (x - 1) for x in range(3)]
    except ZeroDivisionError:
        print("after exception:", x)
    try:
        y
    except NameError as e:
        print(type(e).__name__)
    print([y for y in range(2)])
    try:
        print(y)
    except UnboundLocalError as e:
        print(type(e).__name__, e)
    y = 1


isolation()

# module level
x = "module"
print([x for x in range(3)], x)
try:
    [1 // (x - 1) for x in range(3)]
except ZeroDivisionError:
    print("after exception:", x)
print([q for q in range(2)], "q" in globals())


# a variable of the enclosing function read before its assignment
def unbound():
    r = [z for _ in range(2)]
    z = 1


try:
    unbound()
except Exception as e:
    print(type(e).__name__, e)


# closures capturing the iteration variable share one cell per run of the comprehension
def closures():
    fs = [lambda: x for x in range(3)]
    print([f() for f in fs])
    out = []
    for i in range(2):
        out += [lambda: x for x in range(i, i + 2)]
    print([f() for f in out])
    gs = [(lambda: x, lambda v: x + v) for x in range(2)]
    print([(a(), b(10)) for a, b in gs])
    # a cell made by a comprehension that raised is not reused
    saved = []
    try:
        [saved.append(lambda: x) or 1 // (x - 1) for x in range(3)]
    except ZeroDivisionError:
        pass
    print([f() for f in [lambda: x for x in "ab"]], [f() for f in saved])
    # the enclosing variables are cells as usual
    n = 1
    hs = [lambda: n + k for k in range(2)]
    n = 10
    print([h() for h in hs])
    print([lambda: 0 for x in [1]][0].__qualname__)


closures()
print([lambda: 0 for x in [1]][0].__qualname__)


# nested comprehensions, generator expressions inside and around them
def nested():
    m = [[i * j for j in range(3)] for i in range(3)]
    print(m)
    print([[x for x in range(i)] for i in range(3)])
    print([sum(x * i for x in range(3)) for i in range(3)])
    print(list(([x for x in range(i)] for i in range(3))))
    print([x for x in [i for i in range(4)] if x % 2])
    print([(i, j) for i in range(3) if i for j in range(i)])
    f = lambda n: [x * n for x in range(3)]
    print(f(2))


nested()


# the walrus binds in the enclosing scope
def walrus():
    print([last := x for x in range(3)], last)
    print([[total := total + j for j in range(i)] for i in range(3)] if (total := 0) == 0 else None, total)


walrus()
print([w := x * 2 for x in range(3)], w)


# class bodies: the comprehension does not see the class variables, except in the first
# iterable (evaluated by the class body)
def make(limit):
    class C:
        a = 3
        b = [x * limit for x in range(a)]
        c = {x: limit for x in "ab"}
        try:
            d = [a for x in range(2)]
        except NameError as e:
            d = str(e)
        e = [(lambda: x + limit)() for x in range(2)]
        f = [[y for y in range(x)] for x in range(3)]
        print(sorted(k for k in locals() if not k.startswith("__")))
    return C


C = make(10)
print(C.b, C.c, C.d, C.e, C.f, hasattr(C, "x"))

a = "global a"


class D:
    a = "class a"
    l = [a for _ in range(1)]
    s = {a.upper() for _ in range(1)}
    m = [a for a in range(2)]


print(D.l, D.s, D.m, D.a)


# super() in a comprehension of a method
class Base:
    def name(self, x):
        return "base%d" % x


class Child(Base):
    def name(self, x):
        return [super().name(i) for i in range(x)]


print(Child().name(2))


# locals() in a comprehension: the enclosing variables and the iteration variables
def local_names(n):
    a = 1
    print([sorted(locals().items()) for x in range(1)])
    b = 2
    print([sorted(locals()) for y in range(1) for z in range(1)])
    x = "outer"
    print({k: sorted(locals().items()) for k in range(1)})
    print([[sorted(locals().items()) for x in "i"] for x in "o"])
    print(sorted(locals().items()))
    try:
        [1 // 0 for w in range(1)]
    except ZeroDivisionError:
        print(sorted(locals()))


local_names(0)
print([locals()["q"] for q in ["q"]], "q" in locals())
print([locals() is globals() for x in range(1)], [locals()["x"] for x in range(2)])
print("x" in locals(), x)


class E:
    v = 1
    print([sorted(k for k in locals() if not k.startswith("__")) for x in range(1)])
    print([locals() is locals() for x in range(1)])


# tracebacks report the enclosing function and the line of the comprehension
def failing(n):
    return [
        1 // (x - n)
        for x in range(3)
    ]


try:
    failing(1)
except ZeroDivisionError as e:
    print(frames(e))

try:
    {k: 1 // k for k in range(2)}
except ZeroDivisionError as e:
    print(frames(e))


def failing_set():
    return {1 // x for x in [1, 0]}


try:
    failing_set()
except ZeroDivisionError as e:
    print(frames(e))

try:
    list(1 // x for x in [0])
except ZeroDivisionError as e:
    print(frames(e))

# the comprehension of a lambda, of a generator
g = lambda n: [1 // x for x in range(n)]
try:
    g(2)
except ZeroDivisionError as e:
    print(frames(e))


def gen():
    yield [x for x in range(2)]
    yield {x for x in range(2)}


print(list(gen()))
