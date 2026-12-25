# plain function calls: positional, defaults, keywords
def add(a, b):
    return a + b


def scaled(a, b=2):
    return a * b


def kw(a, *, b):
    return a - b


s = 0
for i in range(1000000):
    s = add(s, i)
    s = scaled(s) - scaled(i, 3)
    s = kw(s, b=1) % 100000007
print(s)
