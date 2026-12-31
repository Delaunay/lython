# version=2
# > 
# >> code
class Name:
    pass

a = Name()
a.x
a.y = 2
# <<

# >> error:: AttributeError: 'Name' has no attribute 'x'
# > 
# >> code
class Custom:
    def __init__(self, a: i32):
        self.a = a

a = Custom(1)
# <<

# > 
# >> code
class Name:
    def __init__(self, x: i32):
        self.x = x

a = Name(2)
a.x
a.x = 4
# <<

# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(0, 1)
b = Point(0, True)
c = Point(y=1, x=0)
# <<

# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(0)
# <<

# >> error:: TypeError: Point() missing 1 required positional argument: 'y'
# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(0, 1, 2)
# <<

# >> error:: TypeError: Point() takes 2 positional arguments but 3 were given
# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(0, "a")
# <<

# >> error:: TypeError: Point() argument 'y' must be `i32`, got `str`
# > 
# >> code
class A:
    pass

a = A(1)
# <<

# >> error:: TypeError: A() takes 0 positional arguments but 1 was given
# > 
# >> code
class D:
    x: i32
    y: str = "s"

a = D(1)
b = D(1, "t")
# <<

# > 
# >> code
class Base:
    x: i32

class Sub(Base):
    y: i32

a = Sub(1)
# <<

# > 
# >> code
class Point:
    x: i32
    y: i32

def make(p):
    return p(0)

q = make(Point)
# <<
