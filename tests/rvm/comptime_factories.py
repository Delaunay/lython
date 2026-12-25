# Compile time factories (docs/comptime.rst): the module level bindings made by calling a function
# of the module run at compile time in lython, the function or class made becomes code of the
# module. CPython runs the same calls when the module runs: the output is the same


# a function returning a function: the captured values are substituted
def make_adder(n):
    def add(x):
        return x + n

    return add


add3 = make_adder(3)
add_big = make_adder(10**30)
add_str = make_adder("!")
print(add3(4), add_big(1), add_str("hi"))
print(add3.__name__, add3.__qualname__, add3.__module__)


# a function captured by another: by its name
def compose(f, g):
    def composed(x):
        return f(g(x))

    return composed


def double(x):
    return 2 * x


def square(x):
    return x * x


double_then_square = compose(square, double)
print(double_then_square(3), compose(double, square)(3))


# a lambda, defaults, keyword only defaults, annotations
def make_scaler(k, offset=0):
    return lambda x, scale=k, *, shift=offset: x * scale + shift


scale5 = make_scaler(5, offset=1)
print(scale5(2), scale5(2, 3), scale5(2, shift=10), scale5.__name__, scale5.__defaults__, scale5.__kwdefaults__)


def typed(kind):
    def convert(value: kind = kind()) -> kind:
        return kind(value)

    return convert


to_int = typed(int)
print(to_int("12") + 1, to_int(), to_int.__annotations__)


# mutable captured values: one list for the two functions, changes are seen by both
def make_stack():
    items = []

    def push(x):
        items.append(x)
        return len(items)

    def pop():
        return items.pop()

    return push, pop


push, pop = make_stack()
push(1)
push(2)
print(push(3), pop(), pop(), push(9))


def make_counter(start):
    state = {"n": start}

    def counter():
        state["n"] += 1
        return state["n"]

    counter.state = state
    return counter


counter = make_counter(10)
print(counter(), counter(), counter.state)


# a recursive function made by a factory, a generator
def make_power(base):
    def power(n):
        return 1 if n == 0 else base * power(n - 1)

    return power


def make_range(step):
    def stepped(n):
        i = 0
        while i < n:
            yield i
            i += step

    return stepped


pow2 = make_power(2)
evens = make_range(2)
print(pow2(10), list(evens(9)), evens.__qualname__)


# classes: made by type(), by a class statement, with methods, class attributes, properties,
# static and class methods, slots, bases
def make_record(name, fields):
    def __init__(self, *args):
        for f, a in zip(fields, args):
            setattr(self, f, a)

    def __repr__(self):
        return name + "(" + ", ".join(f + "=" + repr(getattr(self, f)) for f in fields) + ")"

    def __eq__(self, other):
        return type(self) is type(other) and all(getattr(self, f) == getattr(other, f) for f in fields)

    return type(name, (), {"__init__": __init__, "__repr__": __repr__, "__eq__": __eq__, "fields": tuple(fields)})


Point = make_record("Point", ["x", "y"])
p = Point(1, 2)
print(p, p == Point(1, 2), p == Point(2, 1), Point.fields, Point.__name__, Point.__qualname__)
print(Point.__init__.__qualname__, Point.__hash__)


def make_shape(sides):
    class Shape:
        """a regular shape"""

        count = sides
        kind: str = "polygon"
        names: list

        __slots__ = ("size",)

        def __init__(self, size):
            self.size = size

        @property
        def perimeter(self):
            return self.size * sides

        @staticmethod
        def describe():
            return str(sides) + " sides"

        @classmethod
        def unit(cls):
            return cls(1)

        def __repr__(self):
            return type(self).__name__ + "(" + str(self.size) + ")"

    return Shape


Square = make_shape(4)
sq = Square(3)
print(sq, sq.perimeter, Square.describe(), Square.unit(), Square.count, Square.kind, Square.__doc__)
print(Square.__annotations__, Square.__qualname__, Square.unit.__qualname__)
try:
    sq.other = 1
except AttributeError as e:
    print("slots:", type(e).__name__)


def make_error(name, code):
    class Error(ValueError):
        def __init__(self, message):
            super().__init__(name + ": " + message)
            self.code = code

    Error.__name__ = name
    Error.__qualname__ = name
    return Error


NotFound = make_error("NotFound", 404)
try:
    raise NotFound("missing")
except ValueError as e:
    print(type(e).__name__, e, e.code, NotFound.__mro__[1].__name__)


# a function made by a factory is a pure function: its calls are folded
def make_poly(a, b, c):
    def poly(x):
        return a * x * x + b * x + c

    return poly


poly = make_poly(1, -3, 2)
print([poly(x) for x in range(5)], poly(10))

# a factory whose value has no source form: computed when the program runs, as before


class Box:
    def __init__(self, v):
        self.v = v


def make_box(v):
    return Box(v)


box = make_box(3)
print(box.v)


# values without functions: tables computed at compile time
def table(n):
    out = []
    for i in range(n):
        out.append(i * i)
    return out


def index(words):
    d = {}
    for w in words:
        d.setdefault(len(w), []).append(w)
    return d


SQUARES = table(10)
BY_LENGTH = index(["a", "bb", "cc", "ddd"])
SQUARES.append(100)
print(SQUARES, BY_LENGTH, table(3) is table(3))
