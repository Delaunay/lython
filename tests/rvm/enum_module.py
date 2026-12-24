import enum
from enum import Enum, IntEnum, StrEnum, Flag, IntFlag, auto, unique


class Color(Enum):
    RED = 1
    GREEN = 2
    BLUE = 3


print(Color.RED, repr(Color.GREEN), str(Color.BLUE), Color(1), Color["GREEN"], Color.RED.name, Color.RED.value)
print(list(Color), len(Color), Color.RED in Color, [c.name for c in reversed(Color)])
print(Color.RED is Color(1), Color.RED == 1, Color.RED != Color.BLUE, isinstance(Color.RED, Color), type(Color.RED))
print(Color.__members__.keys(), dict(Color.__members__)["BLUE"], f"{Color.RED}", f"{Color.RED!r}")
print({Color.RED: "r"}[Color.RED], hash(Color.RED) == hash(Color.RED), sorted([Color.BLUE, Color.RED], key=lambda c: c.value))
try:
    Color(9)
except ValueError as e:
    print("ValueError:", e)
try:
    Color["PURPLE"]
except KeyError as e:
    print("KeyError:", e)
try:
    Color.RED = 5
except AttributeError as e:
    print("AttributeError:", e)
match Color.GREEN:
    case Color.RED:
        print("red")
    case Color.GREEN:
        print("green")


class Shape(Enum):
    SQUARE = 2
    DIAMOND = 1
    CIRCLE = 3
    ALIAS_FOR_SQUARE = 2

    def describe(self):
        return f"{self.name} is {self.value}"

    @property
    def double(self):
        return self.value * 2

    @classmethod
    def default(cls):
        return cls.CIRCLE


print(Shape.ALIAS_FOR_SQUARE, Shape.ALIAS_FOR_SQUARE is Shape.SQUARE, list(Shape), list(Shape.__members__))
print(Shape.SQUARE.describe(), Shape.DIAMOND.double, Shape.default())
try:
    @unique
    class Mistake(Enum):
        ONE = 1
        TWO = 2
        UNO = 1
except ValueError as e:
    print("ValueError:", e)


class Auto(Enum):
    A = auto()
    B = auto()
    C = auto()


print(list(Auto), Auto.C.value)


class Named(Enum):
    def _generate_next_value_(name, start, count, last_values):
        return name.lower()

    NORTH = auto()
    SOUTH = auto()


print(Named.NORTH.value, Named("south"))


class Planet(Enum):
    MERCURY = (3.303e+23, 2.4397e6)
    EARTH = (5.976e+24, 6.37814e6)

    def __init__(self, mass, radius):
        self.mass = mass
        self.radius = radius

    @property
    def gravity(self):
        return 6.673e-11 * self.mass / (self.radius * self.radius)


print(Planet.EARTH.value, Planet.EARTH.mass, round(Planet.EARTH.gravity, 3), Planet((3.303e+23, 2.4397e6)))


class Number(IntEnum):
    ONE = 1
    TWO = 2
    THREE = 3


print(Number.ONE + 1, Number.TWO * 2, Number.THREE == 3, Number(2), repr(Number.TWO), str(Number.ONE), f"{Number.ONE}")
print(sorted([Number.THREE, 1, Number.TWO]), [1, 2, 3][Number.ONE], int(Number.THREE), isinstance(Number.ONE, int))


class Mode(StrEnum):
    READ = auto()
    WRITE = "w"


print(Mode.READ, repr(Mode.READ), Mode.WRITE == "w", Mode.READ.upper(), "-".join([Mode.READ, Mode.WRITE]))


class Perm(Flag):
    R = auto()
    W = auto()
    X = auto()
    RW = R | W


rw = Perm.R | Perm.W
print(rw, repr(rw), Perm.RW is rw, Perm.R in rw, Perm.X in rw, bool(Perm.R & Perm.X), list(rw), Perm(7))
print(~Perm.R, Perm.R ^ Perm.RW, Perm(0), repr(Perm(0)), len(Perm.R | Perm.X), Perm.R.value, Perm.X.value)


class Access(IntFlag):
    R = 4
    W = 2
    X = 1


a = Access.R | Access.W
print(a, repr(a), a == 6, a + 1, Access(5), Access.R | 8, int(Access.X), Access.W in a)


class Weekday(Enum):
    MONDAY = 1
    TUESDAY = 2

    @classmethod
    def from_name(cls, name):
        return cls[name.upper()]

    def __str__(self):
        return self.name.capitalize()


print(Weekday.from_name("monday"), str(Weekday.TUESDAY), Weekday.MONDAY.__class__.__name__)
Animal = Enum("Animal", "ANT BEE CAT")
print(list(Animal), Animal.BEE.value, Enum("Pet", [("DOG", 5), ("FISH", 6)]).FISH)
print(enum.EnumType, type(Color), issubclass(Number, int), Color.__name__, isinstance(Color, enum.EnumMeta))
try:
    class Extended(Color):
        PURPLE = 4
except TypeError as e:
    print("TypeError:", e)


class Base(Enum):
    def hello(self):
        return "hello " + self.name


class Child(Base):
    X = 1


print(Child.X.hello(), [m.value for m in Child])
