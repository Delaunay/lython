# the matrix multiplication operators
class M:
    def __init__(self, v):
        self.v = v

    def __matmul__(self, other):
        return M(self.v * other.v)

    def __imatmul__(self, other):
        self.v += other.v
        return self


def deco(f):
    return f


@deco
def g(a, b):
    return a @ b


m = g(M(2), M(3))
print(m.v)
m @= M(4)
print(m.v)
