# NotImplemented makes the operators try the reflected method
class A:
    def __add__(self, other):
        if isinstance(other, int):
            return "A+int"
        return NotImplemented

    def __eq__(self, other):
        return NotImplemented


class B:
    def __radd__(self, other):
        return "B.radd"


print(A() + 1)
print(A() + B())
a = A()
print(a == a, a == A(), a != a)
try:
    A() + "s"
except TypeError as e:
    print("TypeError", e)
print(NotImplemented, bool(NotImplemented) if False else "skip")
print(NotImplemented)
