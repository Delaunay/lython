# zero argument super() inside comprehensions of a method
class A:
    def f(self, x):
        return x * 10


class B(A):
    def f(self, x):
        return [super().f(i) for i in range(x)]

    def g(self):
        return {k: [super().f(k + j) for j in range(2)] for k in range(2)}

    def h(self):
        return list(super().f(i) for i in range(2))


print(B().f(3))
print(B().g())
