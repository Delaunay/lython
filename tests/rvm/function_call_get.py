# function.__call__ and __get__, the __call__ of builtin functions and methods


def add(a, b=1, *, c=0):
    return a + b + c


print(add.__call__(1), add.__call__(1, 2, c=3), type(add).__call__(add, 5))
print(len.__call__([1, 2]), type(len).__call__(max, 3, 4), "__call__" in type(add).__dict__)


class C:
    def __init__(self, v):
        self.v = v

    def get(self, extra=0):
        return self.v + extra


c = C(10)
bound = C.get.__get__(c, C)
print(bound(), bound(5), bound.__self__ is c, C.get.__get__(None, C) is C.get)
print(type(add).__get__(add, 3)(), bound.__call__(1), c.get.__call__(2))
print(callable(add), callable(len), callable(bound))
