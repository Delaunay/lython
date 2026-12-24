import random

# the sequences of CPython's Mersenne Twister for the same seeds
random.seed(42)
print([random.random() for _ in range(3)])
print(random.randint(1, 100), random.randrange(10), random.randrange(0, 100, 5), random.choice("abcdef"))
items = list(range(10))
random.shuffle(items)
print(items, random.sample(range(100), 5), random.uniform(1.5, 2.5))
print(random.getrandbits(1), random.getrandbits(32), random.getrandbits(64), random.getrandbits(100))
print(random.choices("abc", k=5), random.choices([1, 2, 3], weights=[10, 1, 1], k=4))
print(random.gauss(0, 1), random.normalvariate(10, 2), random.expovariate(1.5), random.triangular(0, 10, 3))
print(random.betavariate(2, 3), random.gammavariate(2.0, 1.0), random.lognormvariate(0, 1), random.vonmisesvariate(1, 2))
print(random.paretovariate(3), random.weibullvariate(1, 2), random.binomialvariate(10, 0.3), random.randbytes(4))

for seed in [0, 1, -5, 2**70, 3.5, "hello", b"bytes", "", 12345678901234567890]:
    random.seed(seed)
    print(repr(seed), random.random(), random.randint(0, 10**12))

r = random.Random(7)
state = r.getstate()
first = [r.random() for _ in range(3)]
r.setstate(state)
print(first == [r.random() for _ in range(3)], state[0], len(state[1]), state[2])
r1, r2 = random.Random("seed"), random.Random("seed")
print(r1.random() == r2.random(), r1.sample(["a", "b", "c", "d"], 2), r1.randrange(-10, 10, 3))
big = random.Random(99)
print(big.randrange(10**30), big.randint(-2**80, 2**80), big.choice(range(10**6)))
data = list("abcdefghij")
big.shuffle(data)
print(data, big.sample(data, k=3, counts=None), sorted(big.sample(range(1000), 4)))
print(big.sample(["x", "y"], counts=[3, 2], k=4))

try:
    random.choice([])
except IndexError as e:
    print("IndexError:", e)
try:
    random.randrange(5, 5)
except ValueError as e:
    print("ValueError:", e)
try:
    random.sample([1, 2], 3)
except ValueError as e:
    print("ValueError:", e)
try:
    random.getrandbits(-1)
except ValueError as e:
    print("ValueError:", e)


class MyRandom(random.Random):
    def random(self):
        return 0.5


print(MyRandom().choice([1, 2, 3]), MyRandom().uniform(0, 10))
sr = random.SystemRandom()
v = sr.random()
print(0 <= v < 1, 0 <= sr.randint(1, 6) <= 6, len(sr.randbytes(8)))
random.seed()
print(0 <= random.random() < 1)
