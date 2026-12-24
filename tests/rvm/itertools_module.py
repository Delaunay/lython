import itertools
from itertools import (count, cycle, repeat, accumulate, chain, compress, dropwhile, takewhile,
                       filterfalse, groupby, islice, starmap, tee, zip_longest, product,
                       permutations, combinations, combinations_with_replacement, pairwise, batched)

# infinite iterators
c = count()
print(next(c), next(c), next(c), repr(c))
print(list(islice(count(10, 5), 4)), repr(count(2, 3)), repr(count(1.5)))
print(list(zip("abc", count(1))))
print(list(islice(count(0.5, 0.25), 3)))
print(list(islice(cycle("ab"), 5)), list(cycle([])))
r = repeat("x", 3)
print(repr(r), list(r), list(repeat(7, 0)), list(repeat(1, -2)))
print(list(islice(repeat(None), 2)), repr(repeat(1)))
print(list(map(pow, range(5), repeat(2))))

# accumulate
print(list(accumulate([1, 2, 3, 4, 5])))
print(list(accumulate([1, 2, 3, 4, 5], lambda a, b: a * b)))
print(list(accumulate([3, 1, 4, 1, 5], max)))
print(list(accumulate([1, 2, 3], initial=100)), list(accumulate([])), list(accumulate([], initial=0)))
print(list(accumulate(["a", "b", "c"])))

# chain
print(list(chain("ab", [1, 2], (3,))), list(chain()))
print(list(chain.from_iterable(["xy", "z"])))
print(list(chain.from_iterable(range(i) for i in range(4))))

# compress, dropwhile, takewhile, filterfalse
print(list(compress("ABCDEF", [1, 0, 1, 0, 1, 1])), list(compress(range(10), [0, 1])))
print(list(dropwhile(lambda x: x < 5, [1, 4, 6, 4, 1])))
print(list(takewhile(lambda x: x < 5, [1, 4, 6, 4, 1])))
print(list(filterfalse(lambda x: x % 2, range(10))), list(filterfalse(None, [0, 1, "", "a"])))

# groupby
print([k for k, g in groupby("AAAABBBCCDAABBB")])
print([list(g) for k, g in groupby("AAAABBBCCD")])
data = [("a", 1), ("a", 2), ("b", 3), ("c", 4), ("c", 5)]
for key, group in groupby(data, key=lambda item: item[0]):
    print(key, [v for _, v in group])
groups = list(groupby("aabbc"))
print([(k, list(g)) for k, g in groups])
print([(k, len(list(g))) for k, g in groupby(sorted([3, 1, 3, 2, 1, 3]))])
print(list(groupby([])))

# islice
print(list(islice("ABCDEFG", 2)), list(islice("ABCDEFG", 2, 4)), list(islice("ABCDEFG", 2, None)))
print(list(islice("ABCDEFG", 0, None, 2)), list(islice(range(10), 1, 8, 3)), list(islice("ab", 5, 9)))
it = iter(range(10))
print(list(islice(it, 3)), next(it))
try:
    islice("abc", -1)
except ValueError as e:
    print("ValueError:", e)
try:
    islice("abc", 0, 3, 0)
except ValueError as e:
    print("ValueError:", e)

# starmap, pairwise, batched
print(list(starmap(pow, [(2, 5), (3, 2), (10, 3)])))
print(list(pairwise("ABCDE")), list(pairwise("A")), list(pairwise([])))
print(list(batched("ABCDEFG", 3)), list(batched(range(4), 2)), list(batched([], 2)))
try:
    batched("abc", 0)
except ValueError as e:
    print("ValueError:", e)

# tee
a, b = tee([1, 2, 3])
print(next(a), list(b), list(a))
x, y, z = tee(iter("xyz"), 3)
print(list(x), list(y), list(z))
print(tee([1], 0))
a, b = tee(count())
print([next(a) for _ in range(3)], [next(b) for _ in range(2)])

# zip_longest
print(list(zip_longest("ABCD", "xy", fillvalue="-")))
print(list(zip_longest([1, 2], [3], [4, 5, 6])), list(zip_longest()))

# combinatorics
print(list(product("AB", "xy")))
print(list(product(range(2), repeat=3)))
print(list(product([1, 2], "a", repeat=2)), list(product()), list(product([])))
print(list(permutations("ABC", 2)))
print(list(permutations(range(3))))
print(list(permutations("AB", 3)), len(list(permutations(range(5), 3))))
print(list(combinations("ABCD", 2)))
print(list(combinations(range(4), 3)), list(combinations("AB", 3)), list(combinations("AB", 0)))
print(list(combinations_with_replacement("ABC", 2)))
print(list(combinations_with_replacement([], 2)), list(combinations_with_replacement("A", 0)))

# composed
print(sum(1 for _ in combinations(range(10), 4)))
print(dict(zip_longest("abc", range(2))))
print(list(itertools.chain(*itertools.repeat([1, 2], 2))))
print(sorted(set(map("".join, permutations("aab")))))
