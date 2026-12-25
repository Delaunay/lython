# global variable and builtin lookups inside a function
LIMIT = 7
table = [1, 2, 3]


def work(n):
    s = 0
    for i in range(n):
        s += len(table) + abs(i - LIMIT) + min(i, LIMIT)
    return s


print(work(1000000))
