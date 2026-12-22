def add(a, b=10, *args, c=5, **kwargs):
    return a + b + sum(args) + c + sum(kwargs.values())

print(add(1), add(1, 2), add(1, 2, 3, 4), add(1, c=0), add(1, x=100), add(*[1, 2], **{"c": 1}))

def kwonly(a, *, b, c=3):
    return (a, b, c)

print(kwonly(1, b=2), kwonly(a=1, b=2, c=4))

def counter():
    count = 0
    def inc(step=1):
        nonlocal count
        count += step
        return count
    return inc

c = counter()
c()
c(5)
print(c())

def make_adders():
    return [lambda x, i=i: x + i for i in range(3)]

print([f(10) for f in make_adders()])

def late_binding():
    fs = []
    for i in range(3):
        fs.append(lambda: i)
    return [f() for f in fs]

print(late_binding())

def outer():
    x = "outer"
    def middle():
        def inner():
            return x
        return inner()
    return middle()

print(outer())

total = 0
def use_global():
    global total
    total += 1
    return total

use_global()
print(use_global(), total)

def deco(fn):
    def wrapper(*args, **kwargs):
        return "<" + str(fn(*args, **kwargs)) + ">"
    return wrapper

@deco
@deco
def greet(name):
    return "hi " + name

print(greet("bob"), greet.__name__)

def fact(n):
    return 1 if n <= 1 else n * fact(n - 1)

print(fact(20))
print((lambda *a: len(a))(1, 2, 3), (lambda: None)())

def recursion_limit(n):
    return recursion_limit(n + 1)

try:
    recursion_limit(0)
except RecursionError as e:
    print("recursion", e)

def defaults_evaluated_once(x=[]):
    x.append(1)
    return len(x)

defaults_evaluated_once()
print(defaults_evaluated_once())

square = lambda v: v * v
print(sorted([3, -4, 1], key=square), list(map(square, range(4))))

def walrus(values):
    if (n := len(values)) > 2:
        return n
    return -1

print(walrus([1, 2, 3]), walrus([]))

def shadow_builtin():
    len = 3
    return len

print(shadow_builtin(), len("abc"))
