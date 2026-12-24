# A bare statement (raise, return, yield, pass, break, continue) ending an inline body
# that is followed by a dedent


def reraise():
    try:
        try: int("x")
        except ValueError: raise
    except ValueError as e:
        print("outer caught", e)


reraise()


def early(a):
    if a: return
    return "late"


print(early(1), early(0))


def gen(n):
    for i in range(n):
        if i % 2: yield
    yield "end"


print(list(gen(4)))


def received():
    while True:
        if True: x = yield
        print("got", x)


g = received()
next(g)
g.send(1)
g.send(2)

found = []
for i in range(6):
    if i == 1: continue
    if i == 4: break
    if i == 2: pass
    found.append(i)
print(found)

try:
    if True: raise KeyError("k")
except KeyError as e:
    print("caught", repr(e))
