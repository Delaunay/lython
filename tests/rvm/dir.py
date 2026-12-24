import math


class A:
    x = 1

    def f(self):
        pass


class B(A):
    y = 2


class D:
    def __dir__(self):
        return ["b", "a", "c"]


def g(p, q=1):
    r = 3
    print(dir())


g(1)
b = B()
b.z = 3
print([n for n in dir(b) if not n.startswith("__")])
print([n for n in dir(B) if not n.startswith("__")])
print(dir(D()))
print("__class__" in dir(b), "__init__" in dir(b), "__module__" in dir(B))
print("append" in dir([]), "keys" in dir({}), "upper" in dir("s"), "bit_length" in dir(1))
print("sqrt" in dir(math), "pi" in dir(math), dir(math) == sorted(dir(math)))
print([n for n in dir() if not n.startswith("__")])


class E(int):
    def h(self):
        pass


e = E(3)
print("h" in dir(e), "bit_length" in dir(e), "h" in dir(E))


def fa():
    pass


fa.attr = 1
print("attr" in dir(fa), "__class__" in dir(fa))
try:
    dir(1, 2)
except TypeError as ex:
    print("TypeError:", ex)


# no duplicates, always sorted
class M:
    pass


print(dir(M) == sorted(dir(M)), len(dir(M)) == len(set(dir(M))))


def outer():
    a = 1

    def inner():
        return a

    return dir()


print(outer())
