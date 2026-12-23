# operands are read before the calls of the next operands, which can rebind them
x = 1


def g():
    global x
    x = 100
    return 2


def f(a, b):
    return a, b


print(f(x, g()))
x = 1
print(x + g())
x = 1
print([x, g()])


def outer():
    y = 1

    def h():
        nonlocal y
        y = 50
        return 3

    return y + h(), (y, h())


print(outer())
