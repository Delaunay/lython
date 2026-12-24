# a subscript with a comma is a tuple: d[1,], d[1, 2], d[*a], d[1:2, 3]
d = {(1,): "one", (1, 2): "pair", ((1, 2), 3): "nested", (): "empty"}
print(d[1,], d[(1,)], d[1, 2], d[1, 2,], d[(1, 2), 3], d[()])

a = [1, 2]
print(d[*a], d[*a,], d[(*a,)], d[*a[:1]])


class Key:
    def __getitem__(self, key):
        return key

    def __setitem__(self, key, value):
        print("set", key, value)

    def __delitem__(self, key):
        print("del", key)


k = Key()
print(k[1], k[1,], k[1, 2], k[*a], k[0, *a], k[*a, 3], k[*a, *a])
print(k[1:2], k[1:2,], k[1:2, 3], k[:, ::2], k[1:2:3, *a, 4], k[..., 1:])
print(type(k[1,]).__name__, len(k[*[]]), k[*[]])

# as targets
k[1,] = "a"
k[*a] = "b"
k[1:2, 3] = "c"
del k[1,]
del k[*a, 1:]

d = {}
d[1,] = 1
d[1,] += 10
d[*a] = 2
print(d)
del d[*a]
print(d)

# annotations
x: list[int,] = [1]
print(x, list[int,], tuple[int, str,])
