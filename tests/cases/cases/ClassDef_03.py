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

a = Point()
b = Point().x
# <<

# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(0, 1)
# <<

# >> error:: TypeError: Point() takes no arguments
# > 
# >> code
class Point:
    x: i32
    y: i32

a = Point(x=0, y=1)
# <<

# >> error:: TypeError: Point() takes no arguments
# > 
# >> code
class Config:
    name: str
    size: int

c = Config("a", 1)
# <<

# >> error:: TypeError: Config() takes no arguments
# > 
# >> code
class S:
    __slots__ = ("x",)
    x: i32

s = S(1)
# <<

# >> error:: TypeError: S() takes no arguments
# > 
# >> code
class M:
    a: i32 = 1
    b: i32

m = M(1, 2)
# <<

# >> error:: TypeError: M() takes no arguments
# > 
# >> code
from __future__ import annotations

class P:
    x: i32
    y: i32

p = P(1, 2)
# <<

# >> error:: TypeError: P() takes no arguments
# > 
# >> code
class Base:
    def __init_subclass__(cls):
        pass

class Sub(Base):
    x: i32

s = Sub(1)
# <<

# >> error:: TypeError: Sub() takes no arguments
# > 
# >> code
class A:
    pass

a = A(1)
# <<

# >> error:: TypeError: A() takes no arguments
# > 
# >> code
class D:
    x: i32
    y: str = "s"

a = D()
b = D().y
# <<

# > 
# >> code
class Base:
    x: i32

class Sub(Base):
    y: i32

a = Sub()
# <<

# > 
# >> code
class Base:
    x: i32

class Sub(Base):
    y: i32

a = Sub(1)
# <<

# >> error:: TypeError: Sub() takes no arguments
# > 
# >> code
class Point:
    x: i32
    y: i32

def make(p):
    return p()

q = make(Point)
# <<

# > 
# >> code
class C:
    x: i32

def init(self, v: i32):
    self.x = v

C.__init__ = init
c = C(1)
d = c.x
# <<

# > 
# >> code
class C:
    x: i32

def init(self, v: i32):
    self.x = v

setattr(C, "__init__", init)
c = C(1)
d = c.x
# <<

# > 
# >> code
class C:
    x: i32

def init(self, v: i32):
    self.x = v

name = "__init__"
setattr(C, name, init)
c = C(1)
d = c.x
# <<

# > 
# >> code
class Base:
    def __init_subclass__(cls):
        cls.__init__ = init

def init(self, v: i32):
    self.x = v

class Sub(Base):
    x: i32

s = Sub(1)
d = s.x
# <<

# > 
# >> code
class C:
    x: i32

setattr(C, "x", 1)
c = C(1)
# <<

# >> error:: TypeError: C() takes no arguments
# > 
# >> code
class Point:
    x: i32
    y: i32

p = Point(0, 1)
q = Point(x=0, y=1)
# <<

# >> error:: TypeError: Point() takes no arguments
# >> error:: TypeError: Point() takes no arguments
# > 
# >> code
class C:
    x: i32

def new(cls, v: i32):
    return cls()

C.__new__ = new
c = C(1)
# <<

# > 
# >> code
if True:
    class C:
        def __init__(self, x):
            self.x = x
else:
    class C:
        x: int

c = C(1)
# <<

# > 
# >> code
class C:
    x: i32

def mk():
    return C(1)

class C:
    def __init__(self, a: i32):
        self.a = a

d = mk().a
# <<

# > 
# >> code
class C:
    pass

class K:
    def m(self):
        return C(1)

class C:
    def __init__(self, a: i32):
        self.a = a

d = K().m().a
# <<

# > 
# >> code
class C:
    x: i32

y = 1
c = C(1)
# <<

# >> error:: TypeError: C() takes no arguments
# > 
# >> code
from comptime import splice
import comptime as ct

def init(names):
    return names

class P:
    splice(init(["x"]))

class Q:
    ct.splice(init(["x"]))

p = P(1)
q = Q(1)
# <<

# >> error:: ModuleNotFoundError: No module named 'comptime'
# >> error:: ModuleNotFoundError: No module named 'comptime'
# > 
# >> code
from comptime import quote
import other as ct

class C:
    x: i32
    quote(1)
    ct.splice(1)

c = C(1)
# <<

# >> error:: ModuleNotFoundError: No module named 'comptime'
# >> error:: ModuleNotFoundError: No module named 'other'
# >> error:: TypeError: C() takes no arguments

# > 
# >> code
class C:
    x: i32
    print("x")

c = C(1)
# <<

# >> error:: TypeError: C() takes no arguments
