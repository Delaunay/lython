import dataclasses
from dataclasses import dataclass, field, fields, asdict, astuple, replace, is_dataclass, InitVar
from dataclasses import KW_ONLY, FrozenInstanceError, make_dataclass


@dataclass
class Point:
    x: int
    y: int = 0


p = Point(1, 2)
print(p, Point(3), Point(y=5, x=4), p == Point(1, 2), p != Point(2, 1), p == (1, 2))
print(p.x, p.y, Point.y, Point.__match_args__, Point.__hash__, Point.__doc__ is not None)
print([f.name for f in fields(p)], [f.type for f in fields(Point)], fields(p)[1].default)
print(asdict(p), astuple(p), replace(p, y=10), is_dataclass(p), is_dataclass(Point), is_dataclass(1))
for args, kwargs in [((), {}), ((1, 2, 3), {}), ((1,), {"x": 1}), ((1,), {"z": 1})]:
    try:
        Point(*args, **kwargs)
    except TypeError as e:
        print("TypeError:", e)
match p:
    case Point(a, b):
        print("matched", a, b)


@dataclass
class Inventory:
    name: str
    tags: list = field(default_factory=list)
    count: int = field(default=0, repr=False)
    secret: str = field(default="s", compare=False)
    computed: int = field(init=False, default=-1)


a = Inventory("a")
b = Inventory("a", secret="other")
a.tags.append("x")
print(a, b, a.tags is not b.tags, a == b, Inventory("a") == b, a.computed)
print(Inventory("z", ["t"], 3), asdict(Inventory("n", [Point(1, 2)])))
try:
    replace(a, computed=1)
except ValueError as e:
    print("ValueError:", e)


@dataclass
class Derived(Point):
    z: int = 9
    label: str = "d"


d = Derived(1, 2, 3)
print(d, [f.name for f in fields(Derived)], Derived.__match_args__, isinstance(d, Point))


@dataclass(order=True, frozen=True)
class Version:
    major: int
    minor: int = 0

    def bump(self):
        return replace(self, minor=self.minor + 1)


v1, v2 = Version(1, 2), Version(1, 10)
print(v1 < v2, v1 >= v2, max(v1, v2), sorted([v2, v1, Version(0)]), v1.bump())
print(hash(v1) == hash(Version(1, 2)), {v1: "x"}[Version(1, 2)], len({v1, Version(1, 2)}))
try:
    v1.major = 3
except FrozenInstanceError as e:
    print("FrozenInstanceError:", e, isinstance(e, AttributeError))
try:
    del v1.minor
except FrozenInstanceError as e:
    print("FrozenInstanceError:", e)
try:
    v1 < Point(1)
except TypeError:
    print("TypeError: '<' not supported")


@dataclass
class WithPost:
    a: int
    b: int = 0
    scale: InitVar[int] = 1
    total: int = field(init=False)

    def __post_init__(self, scale):
        self.total = (self.a + self.b) * scale


w = WithPost(1, 2, scale=10)
print(w, w.total, [f.name for f in fields(w)], WithPost(1).total)


@dataclass
class KW:
    a: int
    _: KW_ONLY
    b: int
    c: int = 3


print(KW(1, b=2), KW(1, c=5, b=0), KW.__match_args__)
try:
    KW(1, 2)
except TypeError as e:
    print("TypeError:", e)
try:
    KW(1)
except TypeError as e:
    print("TypeError:", e)


@dataclass(kw_only=True)
class AllKW:
    x: int = 0
    y: int


print(AllKW(y=1))


@dataclass(eq=False)
class NoEq:
    v: int


print(NoEq(1) == NoEq(1), NoEq(1).__hash__ is not None)


@dataclass(unsafe_hash=True)
class Hashed:
    v: int
    w: list = field(default_factory=list, hash=False)


print(hash(Hashed(5)) == hash(Hashed(5, [1])))


@dataclass(repr=False)
class CustomRepr:
    v: int

    def __repr__(self):
        return f"<{self.v}>"


@dataclass
class OwnMethods:
    v: int

    def __eq__(self, other):
        return True


print(CustomRepr(3), OwnMethods(1) == OwnMethods(2), OwnMethods.__hash__)


@dataclass(slots=True)
class Slotted:
    a: int
    b: str = "b"


s = Slotted(1)
print(s, Slotted.__slots__, hasattr(s, "__dict__"))
try:
    s.c = 1
except AttributeError:
    print("AttributeError: no __dict__")

# errors when the class is made
try:
    @dataclass
    class Bad:
        x: int = 1
        y: int
except TypeError as e:
    print("TypeError:", e)
try:
    @dataclass
    class Mutable:
        x: list = []
except ValueError as e:
    print("ValueError:", e)
try:
    @dataclass(order=True)
    class OwnOrder:
        x: int

        def __lt__(self, other):
            return True
except TypeError as e:
    print("TypeError:", e)
try:
    field(default=1, default_factory=list)
except ValueError as e:
    print("ValueError:", e)
try:
    fields(1)
except TypeError as e:
    print("TypeError:", e)
try:
    asdict(Point)
except TypeError as e:
    print("TypeError:", e)


# nested structures
@dataclass
class Line:
    start: Point
    end: Point
    meta: dict = field(default_factory=dict)


line = Line(Point(0, 0), Point(1, 1), {"k": [Point(2)]})
print(asdict(line))
print(astuple(line))
copied = asdict(line)
copied["meta"]["k"].append(1)
print(line.meta)

C = make_dataclass("C", [("x", int), "z", ("y", int, field(default=5))], namespace={"total": lambda self: self.x + self.y})
c = C(1, z=3)
print(c, c.total(), C.__name__, [f.name for f in fields(C)])


@dataclass
class Node:
    value: int
    children: list = field(default_factory=list)


root = Node(1, [Node(2), Node(3, [Node(4)])])
print(root)
print(asdict(root))
rec = Node(0)
rec.children.append(rec)
print(rec)
print(dataclasses.MISSING is not None, repr(fields(Point)[0].default_factory) != "", Point.__dataclass_params__.frozen)
print(fields(Inventory)[1].default_factory is list, fields(Inventory)[2].repr, fields(Inventory)[3].compare)
print(dict(field(metadata={"unit": "m"}).metadata), len(fields(Point)[0].metadata))


# __init__ is generated from source (exec): a real signature, python's argument errors
@dataclass
class Generated:
    a: int
    b: "list[int]" = field(default_factory=list)
    c: str = "c"
    _: KW_ONLY
    d: float = 1.5
    e: InitVar[int] = 0

    def __post_init__(self, e):
        self.total = self.a + e


g = Generated(1, [2], e=3)
print(g, g.total)
print(Generated.__init__.__qualname__, Generated.__init__.__name__, Generated.__init__.__module__)
print(Generated.__init__.__annotations__)
print(Generated.__init__.__defaults__, Generated.__init__.__kwdefaults__)
for args, kwargs in [((), {}), ((1, 2, 3, 4), {}), ((1,), {"z": 0}), ((1,), {"a": 2})]:
    try:
        Generated(*args, **kwargs)
    except TypeError as e:
        print("TypeError", e)


@dataclass(frozen=True)
class SelfField:
    self: int
    other: int = 2


s = SelfField(self=1)
print(s, Generated(5).b is not Generated(5).b)
