# version=2
# > 
# >> code
@e(g, h, i=j)
@f
class a(b, c=d):
    """docstring"""
    pass# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'd' is not defined
# >> error:: NameError: name 'e' is not defined
# >> error:: NameError: name 'g' is not defined
# >> error:: NameError: name 'h' is not defined
# >> error:: NameError: name 'j' is not defined
# >> error:: NameError: name 'f' is not defined
# > 
# >> code
class Name:
    x: i32 = 0
    y: i32 = 1
    z = 1.2

    def __init__(self):
        self.x = 2
# <<


# > 
# >> code
class Base:
    x: i32 = 1
    def __init__(self, v: i32):
        self.v = v
    def get(self) -> i32:
        return self.v


class Derived(Base):
    def twice(self) -> i32:
        return self.get() * 2


class Over(Base):
    def get(self) -> i32:
        return 3


def use(b: Base) -> i32:
    return b.get()


d = Derived(2)
a = d.twice() + d.x + d.v + use(d) + use(Over(1))
# <<

# >> type:: i32

# > 
# >> code
class Base:
    def __init__(self, v: i32):
        self.v = v


class Derived(Base):
    def twice(self) -> i32:
        return self.v * 2


def use(d: Derived) -> i32:
    return d.twice()


a = Derived(1).missing
b = use(Base(1))
# <<

# >> error:: AttributeError: 'Derived' has no attribute 'missing'
# >> error:: TypeError: expression `use(Base(1))` of type `(Base) -> i32` is not compatible with expression `use` of type `(Derived) -> i32`


# > 
# >> code
class A:
    x: i32 = 1
class B(A):
    pass
class C(A):
    # `x` of `C` is another name of the class, not a redeclaration of the `x` of `A`
    x: str = "c"
class D(B, C):
    pass
v: str = D.x
class E(A, B):
    pass
# <<

# >> error:: TypeError: Cannot create a consistent method resolution order (MRO) for bases A, B


# > 
# >> code
class Stmts:
    print(1)
    n = 0
    for i in range(3):
        n += i
    if n > 1:
        big = True
    else:
        big = False
    n
    del i
# <<



# > sema: the type parameters are visible from the bases and the body
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

    def get(self) -> T:
        return self.item

    def other[U](self, u: U) -> U:
        return u
# <<

# > sema: a subscript of a generic class keeps its arguments, an instance of the class is one of them
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

    def get(self) -> T:
        return self.item

class N[T]:
    pass

xs: list[Box[int]] = [Box(1)]
t: tuple[Box[int], int] = (Box(1), 2)
d: dict[str, Box[int]] = {}
d['a'] = xs[0]
c: Box = d['a']

def first(xs: list[Box[int]]) -> int:
    return xs[0].get()

first([Box(1)])
a = Box['int'](1)
n = N['T']()
r = Box[int].get(Box(1))
b: Box[int] = c
# <<

# >> type:: Box[int]

# > sema: a return annotation keeps the arguments
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

    def get(self) -> T:
        return self.item

def make(x: int) -> Box[int]:
    return Box(x)
# <<

# >> type:: (int) -> Box[int]

# > sema: calling a subscript of a generic class builds an instance that keeps the arguments
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

    def get(self) -> T:
        return self.item

class Pair[T, U]:
    def __init__(self, a: T, b: U):
        self.a = a
        self.b = b

b = Box[int](2)
p = Pair[int, str](1, 'a')
# <<

# >> type:: Pair[int, str]

# > sema: the arguments of a call of a generic class are checked against its type parameters
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

class Pair[T, U]:
    def __init__(self, a: T, b: U):
        self.a = a
        self.b = b

a = Box(1)
b = Box[int](2)
c = Box[int]("a")
d = Pair[int, str](1, "a")
e = Pair[int, str]("a", 1)
# <<

# >> error:: TypeError: 'str' object cannot be interpreted as an integer
# >> error:: TypeError: 'str' object cannot be interpreted as an integer
# >> error:: TypeError: Pair.__init__() argument 'b' must be `str`, got `i32`

# > sema: the type parameters of a generic class are not widened to unknown: one name, one type
# >> code
class P[T]:
    def __init__(self, a: T, b: T):
        self.a = a
        self.b = b

class Pair[T, U]:
    def __init__(self, a: T, b: U):
        self.a = a
        self.b = b

good = P(1, 2)
bad = P(1, "a")
# a slice that is not a tuple binds the first parameter alone, a tuple of the wrong length binds
# none of them (the arity of the subscript itself is not checked)
first = Pair[int](1, "a")
wrong = Pair[int, str, float](1, "a", 1.0)
# <<

# >> error:: TypeError: P.__init__() argument 'b' must be `i32`, got `str`
# >> error:: TypeError: Pair.__init__() takes 3 positional arguments but 4 were given

# > sema: an instance of a subscript of a generic class is an instance of the class
# >> code
class Box[T]:
    def __init__(self, item: T):
        self.item = item

    def get(self) -> T:
        return self.item

x = Box[undefined_q](1)
a = Box(1, 2)
b = Box()
d: dict[str, Box[int]] = {}
s: str = d['a']

def use(b: Box[float]):
    b(1)
    s: str = b
    b.missing
# <<

# >> error:: NameError: name 'undefined_q' is not defined
# >> error:: TypeError: Box.__init__() takes 2 positional arguments but 3 were given
# >> error:: TypeError: Box.__init__() missing 1 required positional argument: 'item'
# >> error:: TypeError: expression `s` of type `str` is not compatible with expression `d['a']` of type `Box[int]`
# >> error:: TypeError: 'Box' object is not callable
# >> error:: TypeError: expression `s` of type `str` is not compatible with expression `b` of type `Box[f64]`
# >> error:: AttributeError: 'Box' has no attribute 'missing'


# > 
# >> code
class Config:
    """the class body runs top to bottom"""
    base = 2
    double = base * 2
    names = [base, double]
    for i in range(2):
        pass

    class Inner:
        x: i32 = 1

    def method(self) -> i32:
        return __class__.base + self.Inner.x
# <<


# > 
# >> code
class Name(str):
    pass

class Meters(float):
    pass

def shout(n: Name) -> str:
    return n.upper() + "!"

def double(m: Meters) -> f64:
    return m * 2
# <<


# > 
# >> code
class Counter:
    count = 0

    def __init__(self, start: i32):
        self.start = start

    @classmethod
    def name(cls) -> str:
        return cls.__name__

    @staticmethod
    def double(x: i32) -> i32:
        return x * 2

    def total(self) -> i32:
        return self.start + Counter.double(self.start)

def reset(c: Counter):
    Counter.__init__(c, 0)

nodes = [1]
nodes.append(nodes)
nodes[0] = "first"
z = 1 + 2j
w = 2j * 3
# <<


# > the names a `with` or an unpacking binds in a class body are attributes of the type their binding carries
# >> code
class Ctx:
    def __enter__(self):
        return 5

    def __exit__(self, *args):
        return False


class D:
    with Ctx() as cm:
        got = cm
    a, b = 1, "s"
    use = cm + 1
    both = a, b
    for i in range(3):
        pass
    if True:
        for j in range(3):
            pass
    j = "s"
    while False:
        for k in range(3):
            pass
    k = "s"
    try:
        for m in range(3):
            pass
    except ValueError:
        pass
    m = "s"
# <<

# > the "one name, one type" rule holds for the names a `with` or an unpacking binds
# >> code
class Ctx:
    def __enter__(self):
        return 5

    def __exit__(self, *args):
        return False


class D:
    with Ctx() as cm:
        pass
    cm = "s"
    a, b = 1, 2
    b = "s"
    if True:
        for i in range(3):
            pass
    i = "s"
# <<

# >> error:: TypeError: 'cm' is i32, it cannot be a str; annotate it Any to allow both
# >> error:: TypeError: 'b' is i32, it cannot be a str; annotate it Any to allow both

# > a `def` or a `class` of a block of the class body is a member of the class, a `del` of a block unbinds the attribute of the name
# >> code
class D:
    if True:
        def f(self) -> int:
            return 1

        class C:
            v = 2
    else:
        def f(self) -> int:
            return 2

    try:
        def g(self) -> int:
            return 5
    except Exception:
        pass
    with open(__file__) as fh:
        def h(self) -> int:
            return 6
    c, d = 1, 2
    if True:
        del c
    c = "s"
    try:
        del d
    except Exception:
        pass
    d = "s"
    e, f = 1, 2
    del e, f
    e = "s"
print(D().f(), D.C.v, D().g(), D().h(), D.c, D.d, D.e)
# <<

# > the type of an attribute set from `*args` in __init__ (it outlives the analysis of __init__)
# >> code
class Checks:
    def __init__(self, *checks):
        self.checks = checks

    def first(self):
        return self.checks[0]

    def reset(self):
        self.checks = []
# <<
