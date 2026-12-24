# range with arbitrary precision bounds (python ints are unbounded)
big = 10 ** 30
r = range(big)
print(r, r.start, r.stop, r.step, bool(r), bool(range(big, big)))
try:
    len(r)
except OverflowError as e:
    print("OverflowError", e)
print(r[0], r[-1], r[big - 1], r[12345])
try:
    r[big]
except IndexError as e:
    print("IndexError", e)
try:
    range(10)[2 ** 100]
except IndexError as e:
    print("IndexError", e)
try:
    range(10)[-(2 ** 100)]
except IndexError as e:
    print("IndexError", e)
print(5 in r, big in r, -1 in r, big - 1 in r, 3.0 in r, 2.5 in range(5), "a" in range(5), True in r)
print(r.index(77), r.index(big - 1), r.count(5), r.count(big), range(5).count(3.0))
try:
    r.index(big)
except ValueError as e:
    print("ValueError", e)
try:
    range(3).index("x")
except ValueError as e:
    print("ValueError", e)
print(range(5).index(3.0), range(5).count(True))

# iteration
for i, x in zip(range(4), range(big - 2, big + 2)):
    print(i, x)
print(list(range(big, big + 3)), list(range(big + 3, big, -1)))
print(list(range(-big, -big + 10, 3)))
print(len(range(big, big + 5)), len(range(0, big, big // 4)))
it = iter(range(2 ** 64, 2 ** 64 + 2))
print(next(it), next(it), next(it, "end"))
s = 0
for x in range(2 ** 63 - 2, 2 ** 63 + 2):
    s += x
print(s)

# reversed
print(list(reversed(range(big, big + 3))))
rv = reversed(range(big))
print(next(rv), next(rv))
print(list(reversed(range(0))), list(reversed(range(1, 10, 3))), list(reversed(range(10, 1, -4))))

# slicing
print(r[::2], r[10:20], r[-5:], r[::-1], r[big // 2 : big // 2 + 3])
print(range(10)[::2 ** 100], range(10)[2 ** 100 :], range(10)[-(2 ** 100) :], range(10)[: -(2 ** 100)])
print(list(r[-3:]), len(r[::big // 10]), range(0, 10, 3)[::-1])
try:
    r[::0]
except ValueError as e:
    print("ValueError", e)
try:
    r[1.5:]
except TypeError as e:
    print("TypeError", e)

# equality and hash
print(range(big) == range(0, big), range(big) == range(big + 1), range(0) == range(big, big))
print(range(1, 2, big) == range(1, 3, 2 * big), range(0, 3, 2) == range(0, 4, 2))
print(hash(range(big)) == hash(range(0, big, 1)), hash(range(0)) == hash(range(big, 0)))
print(hash(range(5, 6)) == hash(range(5, 7, 10)), {range(big): 1}[range(0, big)])

# 64 bit edges
print(len(range(-(2 ** 63), 2 ** 63 - 1, 2 ** 62)), range(2 ** 62)[-1], 2 ** 62 - 1 in range(2 ** 62))
try:
    len(range(-(2 ** 63), 2 ** 63 - 1))
except OverflowError as e:
    print("OverflowError", e)
print(len(range(-(2 ** 63), 2 ** 63 - 1, 4)), len(range(2 ** 63 - 1, -(2 ** 63), -3)))
print(range(-(2 ** 63), 2 ** 63)[2 ** 63], range(2 ** 63 - 5, 2 ** 63 + 5)[3:7])

# arguments
class Idx:
    def __index__(self):
        return 10 ** 20


print(range(Idx()), range(1, Idx(), Idx())[-1], range(True, 3))
for bad in [1.5, "3", None]:
    try:
        range(bad)
    except TypeError as e:
        print("TypeError", e)
try:
    range(0, big, 0)
except ValueError as e:
    print("ValueError", e)
try:
    r["a"]
except TypeError as e:
    print("TypeError", e)
print(r[Idx()], sum(range(big, big + 4)), max(range(big, big + 3)), min(range(big, big - 3, -1)))
