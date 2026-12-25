# Decorators run at compile time (docs/comptime.rst, "Compile time factories"): a module level
# def / class whose decorators call functions of the module is made by the compile time VM, the
# value the decorators return becomes code of the module. CPython applies the same decorators
# when the module runs: the output is the same


# a function decorator returning a wrapper: the decorated function is kept under a hidden name
def memoize(f):
    cache = {}

    def wrapper(n):
        if n not in cache:
            cache[n] = f(n)
        return cache[n]

    wrapper.cache = cache
    return wrapper


@memoize
def fib(n):
    return n if n < 2 else fib(n - 1) + fib(n - 2)


print(fib(60), fib.__name__, fib.__qualname__, len(fib.cache))


# decorators with arguments, stacked
def repeat(times):
    def decorate(f):
        def repeated(*args):
            return [f(*args) for _ in range(times)]

        return repeated

    return decorate


def tagged(tag):
    def decorate(f):
        f.tag = tag
        return f

    return decorate


@repeat(3)
@tagged("greeting")
def hello(name):
    return "hello " + name


print(hello("bob"), hello.__name__)


# a decorator registering functions in a table
def table():
    entries = {}

    def register(name):
        def decorate(f):
            entries[name] = f
            return f

        return decorate

    return entries, register


OPS, op = table()


@op("add")
def add(a, b):
    return a + b


@op("mul")
def mul(a, b):
    return a * b


print(sorted(OPS), OPS["add"](2, 3), OPS["mul"](2, 3), OPS["add"] is add)


# a class decorator adding methods from the annotations (a small dataclass)
def record(cls):
    fields = tuple(cls.__annotations__)
    defaults = {f: getattr(cls, f) for f in fields if hasattr(cls, f)}

    def __init__(self, *args, **kwargs):
        values = dict(defaults)
        values.update(zip(fields, args))
        values.update(kwargs)
        for f in fields:
            setattr(self, f, values[f])

    def __repr__(self):
        return cls.__name__ + "(" + ", ".join(f + "=" + repr(getattr(self, f)) for f in fields) + ")"

    def __eq__(self, other):
        return isinstance(other, cls) and all(getattr(self, f) == getattr(other, f) for f in fields)

    cls.__init__ = __init__
    cls.__repr__ = __repr__
    cls.__eq__ = __eq__
    cls.__hash__ = None
    cls.__match_args__ = fields
    return cls


@record
class Vec:
    """a vector"""

    x: int
    y: float = 0.0
    tags: tuple[str, ...] = ()

    def norm2(self):
        return self.x * self.x + self.y * self.y

    def scaled(self, k):
        return Vec(self.x * k, self.y * k)


v = Vec(3, 4.0)
print(v, v.norm2(), v.scaled(2), Vec(1) == Vec(1, 0.0), Vec.__doc__, Vec.__match_args__)
print(Vec.__annotations__, Vec.__init__.__qualname__, Vec.norm2.__qualname__)
match v:
    case Vec(a, b):
        print("match", a, b)


# a class decorator replacing the class
def singleton(cls):
    return cls()


@singleton
class settings:
    debug = False

    def describe(self):
        return "debug" if self.debug else "release"


print(settings.describe(), type(settings).__name__)


# a decorator using super() in the methods it keeps
def with_str(cls):
    def __str__(self):
        return "<" + cls.__name__ + " " + repr(self) + ">"

    cls.__str__ = __str__
    return cls


@with_str
class Named(Exception):
    def __init__(self, name):
        super().__init__(name)
        self.name = name


print(str(Named("x")), Named("y").args)
