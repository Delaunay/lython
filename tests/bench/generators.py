# generators, comprehensions and iteration
def gen(n):
    for i in range(n):
        if i % 3:
            yield i * 2


total = sum(gen(1000000))
squares = [x * x for x in range(500000) if x & 1]
pairs = {k: v for k, v in zip(range(100000), range(100000, 200000))}
print(total, len(squares), squares[-1], len(pairs))
