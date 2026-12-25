# a class heavy program: inheritance, super(), properties, dunder methods
class Shape:
    def __init__(self, name):
        self.name = name

    def area(self):
        return 0

    def describe(self):
        return self.area() * 2


class Rect(Shape):
    def __init__(self, w, h):
        super().__init__("rect")
        self.w = w
        self.h = h

    def area(self):
        return self.w * self.h


class Square(Rect):
    def __init__(self, s):
        super().__init__(s, s)

    @property
    def side(self):
        return self.w


class Vec:
    __slots__ = ("x", "y")

    def __init__(self, x, y):
        self.x = x
        self.y = y

    def __add__(self, other):
        return Vec(self.x + other.x, self.y + other.y)

    def __eq__(self, other):
        return self.x == other.x and self.y == other.y


total = 0
v = Vec(0, 0)
one = Vec(1, 2)
for i in range(200000):
    s = Square(i % 10) if i % 2 else Rect(i % 7, 3)
    total += s.describe()
    if isinstance(s, Square):
        total += s.side
    v = v + one
print(total, v.x, v.y, v == Vec(200000, 400000))
