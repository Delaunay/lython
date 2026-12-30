import shadowed
import shadowed as sh


def f(a, b=1):
    return a + b


shadowed.f(1)
sh.g()
shadowed.nope()
f(1)
