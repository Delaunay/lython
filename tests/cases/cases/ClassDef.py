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
