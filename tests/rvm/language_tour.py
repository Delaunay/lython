# A tour of the language lython supports: one program that touches every feature of the
# core language once, in the order a reader would learn them. It imports nothing (it runs on
# the core VM, without lib/), its output is CPython's (language_tour.out) and sema accepts it.
# The features are tested in depth by the other tests/rvm programs: this one is the summary.


# --- 1. literals and numbers ------------------------------------------------------------------
print("== numbers")
print(1 + 2 * 3, 7 / 2, 7 // 2, -7 // 2, 7 % 3, -7 % 3, 2 ** 10, 2 ** -1)
print(0x1F, 0o17, 0b101, 1_000_000, 1.5e3, 3j * 2j, abs(3 + 4j))
print(2 ** 100, -(2 ** 70) // 3, (2 ** 64) % 1000)
print(6 & 3, 6 | 3, 6 ^ 3, ~6, 1 << 40, 1024 >> 3)
print(round(2.675, 2), round(2.5), divmod(-17, 5), pow(3, 4, 5), int("ff", 16), float("1e-3"))
print(True + True, None is None, 0.1 + 0.2 == 0.3, 1 < 2 < 3 > 2)
counter = 10
counter += 5
counter //= 2
counter **= 2
print(counter)


# --- 2. strings and bytes ---------------------------------------------------------------------
print("== strings")
name = "lython"
print(name.upper(), name[1:4], name[::-1], name * 2, len(name), "th" in name)
print("-".join(["a", "b", "c"]), "a,b,,c".split(","), "  pad  ".strip(), "x".center(5, "*"))
print("caf\u00e9", "\x41\t|", r"raw\n", 'single', """triple""")
width = 8
pi = 3.14159
print(f"{name!r:>{width}}|{pi:.2f}|{255:#x}|{1234567:,}|{width=}|{'nested ' + name}")
print("%s has %d letters" % (name, len(name)), "{0}-{1}-{0}".format("a", "b"))
data = b"bytes\x00\xff"
print(data, data[0], data.hex(), bytearray(b"ab") + b"c", "\u00e9".encode("utf-8"))
print("implicit " "concatenation", repr("quote's"), ascii("\u00e9"), str(12), ord("A"), chr(97))


# --- 3. containers ----------------------------------------------------------------------------
print("== containers")
items = [3, 1, 2]
items.append(5)
items.extend([4, 0])
items.sort()
print(items, items[-1], items[1:3], items[::2], sorted(items, reverse=True), 3 in items)
items[0:2] = [10, 11]
del items[-1]
print(items, items.index(11), items.count(10), items.pop(), items)
point = (1, 2, 3)
first, *rest = point
print(first, rest, point[1:], len(point), point + (4,), point * 2)
ages = {"ada": 36, "alan": 41}
ages["grace"] = 85
ages.update(linus=54)
print(ages, ages.get("bob", 0), list(ages.keys()), ages.pop("linus"), "ada" in ages)
print(ages | {"bob": 1}, {**ages, "ada": 37}, dict(zip("ab", [1, 2])))
colors = {"red", "green"}
colors.add("blue")
print(sorted(colors), sorted(colors & {"red", "pink"}), sorted(colors | {"pink"}), sorted(colors - {"red"}))
print(frozenset([1, 2]) == frozenset([2, 1]), set(), (), [], {})
grid = [[r * 3 + c for c in range(3)] for r in range(3)]
print(grid, [x for row in grid for x in row if x % 2 == 0])
print({k: v for k, v in ages.items() if v > 40}, {n % 3 for n in range(10)}, sum(n * n for n in range(5)))
print(list(enumerate("ab", 1)), list(zip([1, 2], "xy")), list(map(abs, [-1, 2])), list(filter(None, [0, 1, 2])))
print(any([0, 1]), all([]), min([4, 2, 8]), max("abc"), list(reversed(range(4))), list(range(10, 0, -3)))


# --- 4. control flow --------------------------------------------------------------------------
print("== control flow")
for number in range(1, 16):
    if number % 15 == 0:
        print("FizzBuzz", end=" ")
    elif number % 3 == 0:
        print("Fizz", end=" ")
    elif number % 5 == 0:
        print("Buzz", end=" ")
    else:
        print(number, end=" ")
print()

total = 0
while True:
    total += 1
    if total < 3:
        continue
    if total > 5:
        break
print("total", total)

for candidate in [2, 4, 6]:
    if candidate % 2:
        break
else:
    print("for-else: no odd number")

stack = [1, 2, 3]
while (top := stack.pop()) != 1:
    print("popped", top)

sign = "positive" if total > 0 else "not positive"
print(sign, total and "truthy", 0 or "fallback", not total)


def describe(value):
    match value:
        case 0 | 1:
            return "bit"
        case int(n) if n < 0:
            return f"negative {n}"
        case int():
            return "int"
        case str() as text:
            return f"str {text}"
        case [first_item, *others]:
            return f"list starting {first_item} with {len(others)} more"
        case {"kind": "user", "id": user_id}:
            return f"user {user_id}"
        case Point(x=0, y=0):
            return "origin"
        case _:
            return "something else"


class Point:
    __match_args__ = ("x", "y")

    def __init__(self, x: int, y: int) -> None:
        self.x = x
        self.y = y


for sample in [1, -4, 42, "hi", [1, 2, 3], {"kind": "user", "id": 7}, Point(0, 0), 2.5]:
    print(describe(sample))


# --- 5. functions -----------------------------------------------------------------------------
print("== functions")


def greet(who: str, greeting: str = "hello", *extra: str, punct: str = "!", **options: int) -> str:
    return f"{greeting} {who}{punct} {extra} {sorted(options.items())}"


print(greet("ada"))
print(greet("alan", "hi", "a", "b", punct="?", level=2, depth=1))
print(greet(*["grace", "hey"], **{"punct": "."}))


def positional_only(a: int, b: int, /, c: int, *, d: int) -> int:
    return a + b * c - d


print(positional_only(1, 2, c=3, d=4))


def make_counter():
    count = 0

    def increment() -> int:
        nonlocal count
        count += 1
        return count

    return increment


tick = make_counter()
tick()
print("counter", tick())

calls = 0


def bump() -> None:
    global calls
    calls += 1


bump()
bump()
print("calls", calls)


def trace(label: str):
    def decorator(func):
        def wrapper(*args: int) -> int:
            result = func(*args)
            print(f"{label}{args} -> {result}")
            return result

        return wrapper

    return decorator


@trace("add")
def add(a: int, b: int) -> int:
    return a + b


add(2, 3)


def factorial(n: int) -> int:
    return 1 if n <= 1 else n * factorial(n - 1)


square = lambda x: x * x
print(factorial(20), square(9), sorted(["bb", "a", "ccc"], key=len), (lambda *a: a)(1, 2))
print(add.__name__ if hasattr(add, "__name__") else "?", callable(square), factorial.__name__)


# --- 6. generators ----------------------------------------------------------------------------
print("== generators")


def fibonacci(limit: int):
    a, b = 0, 1
    while a < limit:
        yield a
        a, b = b, a + b


def chain(*iterables):
    for iterable in iterables:
        yield from iterable


def accumulator():
    running = 0
    while True:
        received = yield running
        running += received


print(list(fibonacci(100)), list(chain("ab", [1, 2])))
acc = accumulator()
next(acc)
acc.send(10)
print("accumulated", acc.send(5))
iterator = iter([1, 2])
print(next(iterator), next(iterator), next(iterator, "done"))
squares = (n * n for n in range(4))
print(type(squares).__name__, list(squares), list(squares))


# --- 7. classes -------------------------------------------------------------------------------
print("== classes")


class Shape:
    count = 0

    def __init__(self, name: str) -> None:
        self.name = name
        Shape.count += 1

    def area(self) -> float:
        raise NotImplementedError

    def __repr__(self) -> str:
        return f"{type(self).__name__}({self.name!r}, area={self.area():.1f})"

    def __lt__(self, other: "Shape") -> bool:
        return self.area() < other.area()

    @classmethod
    def made(cls) -> int:
        return cls.count

    @staticmethod
    def unit() -> str:
        return "cm"


class Rect(Shape):
    def __init__(self, w: float, h: float) -> None:
        super().__init__("rect")
        self._w = w
        self.h = h

    @property
    def w(self) -> float:
        return self._w

    @w.setter
    def w(self, value: float) -> None:
        self._w = max(0.0, value)

    def area(self) -> float:
        return self.w * self.h


class Square(Rect):
    def __init__(self, side: float) -> None:
        super().__init__(side, side)
        self.name = "square"


shapes = [Rect(2.0, 3.0), Square(2.0)]
shapes[0].w = -1.0
print(sorted(shapes), Shape.made(), Shape.unit(), shapes[1].w)
print(isinstance(shapes[1], Rect), issubclass(Square, Shape), [c.__name__ for c in Square.__mro__])


class Vector:
    __slots__ = ("x", "y")

    def __init__(self, x: int, y: int) -> None:
        self.x = x
        self.y = y

    def __add__(self, other: "Vector") -> "Vector":
        return Vector(self.x + other.x, self.y + other.y)

    def __mul__(self, k: int) -> "Vector":
        return Vector(self.x * k, self.y * k)

    def __rmul__(self, k: int) -> "Vector":
        return self * k

    def __eq__(self, other: object) -> bool:
        return isinstance(other, Vector) and (self.x, self.y) == (other.x, other.y)

    def __hash__(self) -> int:
        return hash((self.x, self.y))

    def __repr__(self) -> str:
        return f"Vector({self.x}, {self.y})"

    def __iter__(self):
        yield self.x
        yield self.y

    def __len__(self) -> int:
        return 2

    def __getitem__(self, index: int) -> int:
        return (self.x, self.y)[index]

    def __bool__(self) -> bool:
        return bool(self.x or self.y)


v = Vector(1, 2) + Vector(3, 4) * 2
print(v, 3 * Vector(1, 1), list(v), len(v), v[1], bool(Vector(0, 0)), {v, Vector(7, 10)})


class Multiplier:
    def __init__(self, factor: int) -> None:
        self.factor = factor

    def __call__(self, value: int) -> int:
        return value * self.factor


class Registry:
    members: list = []

    def __init_subclass__(cls, **kwargs) -> None:
        super().__init_subclass__(**kwargs)
        Registry.members.append(cls.__name__)


class PluginA(Registry):
    pass


class PluginB(Registry):
    pass


class Positive:
    def __set_name__(self, owner: type, attr: str) -> None:
        self.attr = "_" + attr

    def __get__(self, obj: object, objtype: object = None) -> int:
        return getattr(obj, self.attr)

    def __set__(self, obj: object, value: int) -> None:
        if value <= 0:
            raise ValueError(f"{self.attr[1:]} must be positive")
        setattr(obj, self.attr, value)


class Order:
    quantity = Positive()


class Left:
    def hello(self) -> str:
        return "left " + super().hello()


class Right:
    def hello(self) -> str:
        return "right"


class Both(Left, Right):
    pass


order = Order()
order.quantity = 3
print(Multiplier(3)(7), Registry.members, order.quantity, Both().hello(), getattr(order, "missing", "none"))


# --- 8. exceptions and context managers -------------------------------------------------------
print("== exceptions")


class AppError(Exception):
    def __init__(self, code: int) -> None:
        super().__init__(f"code {code}")
        self.code = code


def risky(n: int) -> float:
    try:
        if n == 0:
            raise AppError(42)
        return 10 / (n - 1)
    except ZeroDivisionError as error:
        raise ValueError("bad input") from error
    finally:
        print("finally", n)


for n in [2, 0, 1]:
    try:
        result = risky(n)
    except AppError as error:
        print("AppError", error, error.code)
    except ValueError as error:
        print("ValueError", error, "caused by", type(error.__cause__).__name__)
    else:
        print("result", result)

try:
    order.quantity = -1
except (TypeError, ValueError) as error:
    print("caught", repr(error))

try:
    raise ExceptionGroup("many", [KeyError("k"), TypeError("t")])
except* KeyError as group:
    print("except* KeyError", group.exceptions)
except* TypeError as group:
    print("except* TypeError", group.exceptions)

try:
    assert 1 + 1 == 3, "math is broken"
except AssertionError as error:
    print("assert:", error)


class Resource:
    def __init__(self, name: str) -> None:
        self.name = name

    def __enter__(self) -> "Resource":
        print("open", self.name)
        return self

    def __exit__(self, kind: object, value: object, tb: object) -> bool:
        print("close", self.name, kind.__name__ if kind else None)
        return kind is KeyError


with Resource("a") as a, Resource("b") as b:
    print("using", a.name, b.name)

with Resource("c"):
    raise KeyError("swallowed")
print("after swallowed error")


# --- 9. coroutines (driven by hand, without asyncio) ------------------------------------------
print("== async")


class Ticker:
    def __init__(self, n: int) -> None:
        self.n = n

    def __aiter__(self) -> "Ticker":
        return self

    async def __anext__(self) -> int:
        if self.n == 0:
            raise StopAsyncIteration
        self.n -= 1
        return self.n

    async def __aenter__(self) -> "Ticker":
        print("async enter")
        return self

    async def __aexit__(self, kind: object, value: object, tb: object) -> None:
        print("async exit")


async def double(x: int) -> int:
    return x * 2


async def main() -> list:
    values = []
    async with Ticker(3) as ticker:
        async for t in ticker:
            values.append(await double(t))
    return values + [x async for x in Ticker(2)]


coroutine = main()
try:
    coroutine.send(None)
except StopIteration as done:
    print("main returned", done.value)


# --- 10. typing ------------------------------------------------------------------------------
print("== typing")
type Pair[T] = tuple[T, T]


def swap[T](pair: Pair[T]) -> Pair[T]:
    return (pair[1], pair[0])


class Box[T]:
    def __init__(self, item: T) -> None:
        self.item = item

    def get(self) -> T:
        return self.item


annotated: dict[str, list[int]] = {"a": [1]}
print(swap((1, 2)), Box("x").get(), Pair.__name__, annotated, int | None, list[int])
print(swap.__annotations__["return"], Box.__type_params__)


# --- 11. introspection and builtins ----------------------------------------------------------
print("== builtins")
namespace = {"x": 2}
exec("y = x * 21", namespace)
print(eval("y + 0", namespace), type(3).__name__, id(name) == id(name), hash(1) == hash(1.0))
setattr(order, "note", "fragile")
print(vars(order), hasattr(order, "note"), "note" in dir(order))
del order.note
print(hasattr(order, "note"), isinstance(True, int), type("Dyn", (), {"k": 1})().k)
print("done")
