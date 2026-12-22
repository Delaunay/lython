def classify(value):
    match value:
        case 0:
            return "zero"
        case int(n) if n < 0:
            return "negative"
        case [x, y]:
            return f"pair {x} {y}"
        case [first, *others]:
            return f"list starting {first} with {len(others)} more"
        case {"kind": kind, **rest}:
            return f"dict {kind} {sorted(rest)}"
        case str() | float(0.5):
            return "text"
        case None:
            return "none"
        case _:
            return "other"

for v in [0, -5, [1, 2], [1, 2, 3], {"kind": "k", "a": 1}, "s", None, 3.5]:
    print(classify(v))

class Shape:
    __match_args__ = ("w", "h")

    def __init__(self, w, h):
        self.w = w
        self.h = h

match Shape(2, 3):
    case Shape(w, h=3):
        print("shape", w)

i = 0
while i < 10:
    i += 1
    if i % 2:
        continue
    if i > 6:
        break
else:
    print("no break")
print("i =", i)

for n in range(3):
    pass
else:
    print("for else", n)

x = 0
while (x := x + 1) < 5:
    pass
print("walrus", x)

data = [5, 3, 8, 1]
result = [v for v in data if v > 2 and v < 8 or v == 1]
print(result)
print([y for x in [[1, 2], [3]] for y in x], {i: i * i for i in range(4) if i})

def bubble(items):
    items = list(items)
    n = len(items)
    for i in range(n):
        for j in range(n - i - 1):
            if items[j] > items[j + 1]:
                items[j], items[j + 1] = items[j + 1], items[j]
    return items

print(bubble([5, 2, 9, 1, 5, 6]))

def primes(limit):
    sieve = [True] * limit
    sieve[0] = sieve[1] = False
    for i in range(2, int(limit ** 0.5) + 1):
        if sieve[i]:
            for j in range(i * i, limit, i):
                sieve[j] = False
    return [i for i, p in enumerate(sieve) if p]

print(primes(50))

matrix = [[1, 2, 3], [4, 5, 6]]
print([list(row) for row in zip(*matrix)])

import math
print(math.sqrt(16), math.floor(2.7), math.ceil(2.1), round(math.pi, 4), math.gcd(12, 18))
from math import factorial as fac
print(fac(5))

big = 0
for k in range(200000):
    big += k % 7
print(big)

text = "the quick brown fox jumps over the lazy dog"
freq = {}
for word in text.split():
    for ch in word:
        freq[ch] = freq.get(ch, 0) + 1
top = sorted(freq.items(), key=lambda kv: (-kv[1], kv[0]))[:3]
print(top)

a = b = [1]
a.append(2)
print(b, a is b)
del a
try:
    a
except NameError:
    print("a deleted")

print(*[1, 2, 3], sep="-", end="!")
print()
nested = f"{'nested ' + str(len([1, 2]))}"
print(nested, "{0:{1}}|".format(5, 4))
s = 0
for i in range(10):
    s += i if i % 2 == 0 else -i
print(s)
print(isinstance([], list), list.__name__, int("7") + 1, str.join("-", ["a", "b"]))
