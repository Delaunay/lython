class Point:
    dims = 2

    def __init__(self, x, y):
        self.x = x
        self.y = y

    def __add__(self, other):
        return Point(self.x + other.x, self.y + other.y)

    def __eq__(self, other):
        return self.x == other.x and self.y == other.y

    def __repr__(self):
        return f"Point({self.x}, {self.y})"

    def norm2(self):
        return self.x ** 2 + self.y ** 2

    @property
    def magnitude(self):
        return self.norm2() ** 0.5

    @staticmethod
    def origin():
        return Point(0, 0)

    @classmethod
    def from_tuple(cls, t):
        return cls(*t)

p = Point(3, 4)
print(p, p + Point(1, 1), p == Point(3, 4), p != Point(0, 0), p.magnitude, Point.dims, p.dims)
print(Point.origin(), Point.from_tuple((5, 6)), str(p), [p])

class Animal:
    def __init__(self, name):
        self.name = name

    def speak(self):
        return "..."

    def describe(self):
        return f"{self.name} says {self.speak()}"

class Dog(Animal):
    def speak(self):
        return "woof"

class Puppy(Dog):
    def __init__(self, name, age):
        super().__init__(name)
        self.age = age

    def speak(self):
        return super().speak() + "!"

pup = Puppy("rex", 1)
print(pup.describe(), pup.age, isinstance(pup, Animal), issubclass(Puppy, Dog), type(pup).__name__)
print([c.__name__ for c in Puppy.__mro__])

class A:
    def who(self):
        return "A"

class B(A):
    def who(self):
        return "B" + super().who()

class C(A):
    def who(self):
        return "C" + super().who()

class D(B, C):
    def who(self):
        return "D" + super().who()

print(D().who(), [k.__name__ for k in D.__mro__])

class Stack:
    def __init__(self):
        self.items = []

    def __len__(self):
        return len(self.items)

    def __getitem__(self, i):
        return self.items[i]

    def __setitem__(self, i, v):
        self.items[i] = v

    def __contains__(self, v):
        return v in self.items

    def __iter__(self):
        return iter(self.items)

    def __bool__(self):
        return len(self.items) > 0

    def push(self, v):
        self.items.append(v)
        return self

s = Stack()
print(bool(s), len(s))
s.push(1).push(2).push(3)
s[0] = 10
print(len(s), s[0], 2 in s, list(s), bool(s), [v * 2 for v in s])

class Counter:
    def __init__(self, limit):
        self.limit = limit
        self.n = 0

    def __iter__(self):
        return self

    def __next__(self):
        if self.n >= self.limit:
            raise StopIteration
        self.n += 1
        return self.n

print(list(Counter(4)), sum(Counter(10)))

class Temperature:
    def __init__(self):
        self._c = 0

    @property
    def celsius(self):
        return self._c

    @celsius.setter
    def celsius(self, value):
        if value < -273:
            raise ValueError("too cold")
        self._c = value

t = Temperature()
t.celsius = 25
print(t.celsius)
try:
    t.celsius = -300
except ValueError as e:
    print("error:", e)

class Callable:
    def __call__(self, x):
        return x * 3

print(Callable()(4), callable(Callable()), callable(1))

class Vec:
    def __init__(self, *v):
        self.v = list(v)

    def __mul__(self, k):
        return Vec(*[x * k for x in self.v])

    def __rmul__(self, k):
        return self * k

    def __lt__(self, other):
        return sum(self.v) < sum(other.v)

    def __hash__(self):
        return hash(tuple(self.v))

    def __eq__(self, other):
        return self.v == other.v

    def __repr__(self):
        return "Vec" + repr(tuple(self.v))

print(Vec(1, 2) * 2, 3 * Vec(1, 1), sorted([Vec(5), Vec(1), Vec(3)]), Vec(1) < Vec(2), Vec(2) > Vec(1))
print(len({Vec(1, 2), Vec(1, 2), Vec(2)}))

class Base:
    registry = []

    def __init__(self):
        Base.registry.append(type(self).__name__)

class Child(Base):
    pass

Child()
Base()
print(Base.registry, hasattr(Child(), "registry"), getattr(Child, "missing", "default"))

obj = Point(1, 2)
setattr(obj, "z", 3)
print(obj.z, getattr(obj, "x"), vars(obj))
delattr(obj, "z")
print(hasattr(obj, "z"))

class Node:
    def __init__(self, value, children=None):
        self.value = value
        self.children = children or []

    def total(self):
        return self.value + sum(c.total() for c in self.children)

tree = Node(1, [Node(2, [Node(4)]), Node(3)])
print(tree.total())

def make_class(base):
    class Dynamic(base):
        def hello(self):
            return "dynamic " + self.speak()
    return Dynamic

print(make_class(Dog)("x").hello())
print(type("T", (), {"v": 1})().v)
