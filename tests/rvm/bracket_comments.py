# comments inside brackets are ignored, like the newlines
print(1 # c
)
x = [1, # a
     2]  # end
d = {  # open
    "a": 1,  # one
    # alone
    "b": 2,
}
s = {1,  # x
     2}
t = (  # t
    3,
)
print(d, s, t, x)


def f(a,  # first
      b=2,  # second
      *args,  # rest
      **kw):  # kw
    return a + b + len(args) + len(kw)


print(f(1,  # arg
        b=3,  # keyword
        ))
print(x[  # index
    0], x[  # slice
    0:  # stop
    1])
from math import (  # names
    floor,  # first
    # alone
    ceil,
)
print(floor(2.5), ceil(2.5))


class C(  # bases
    object,
):
    pass


print(C.__name__)
print([i  # element
       for i in range(5)  # loop
       if i % 2])  # condition
print({k: v  # dict comprehension
       for k, v in d.items()})
lam = (lambda a,  # parameter
       b: a * b)
print(lam(2, 3))
total = (1 +  # one
         2 -  # two
         # alone
         3)
print(total)


def deco(n):
    def wrap(fn):
        return fn
    return wrap


@deco(  # decorator
    1)
def g():
    return "g"


print(g())
print(f"{x[0]}", "#",  # after a string with a hash
      '#')
