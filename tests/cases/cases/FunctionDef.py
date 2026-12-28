# version=2
# > 
# >> code
@j
def a(b, c=d, /, e=f, *g, h=i, **j) -> bool:
    """docstring"""
    return True# <<

# >> error:: NameError: name 'd' is not defined
# >> error:: NameError: name 'f' is not defined
# >> error:: NameError: name 'i' is not defined
# >> error:: NameError: name 'j' is not defined

# > 
# >> code
@j
def a(b, c=d, *e, f=g, **h) -> bool:
    """docstring"""
    return True# <<

# >> error:: NameError: name 'd' is not defined
# >> error:: NameError: name 'g' is not defined
# >> error:: NameError: name 'j' is not defined
# > 
# >> code
@j(l, m, c=n)
@k
def a(b: bool, d: bool = True):
    pass# <<

# >> error:: NameError: name 'j' is not defined
# >> error:: NameError: name 'l' is not defined
# >> error:: NameError: name 'm' is not defined
# >> error:: NameError: name 'n' is not defined
# >> error:: NameError: name 'k' is not defined



# > 
# >> code
@j
def a(b, c=d, *e, f=g, **h) -> bool:
    """docstring"""
    return True
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'd' is not defined
# >> error:: NameError: name 'g' is not defined
# >> error:: NameError: name 'j' is not defined

# > 
# >> code
@j(l, m, c=n)
@k
def a(b: bool, d: bool = True):
    pass
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'j' is not defined
# >> error:: NameError: name 'l' is not defined
# >> error:: NameError: name 'm' is not defined
# >> error:: NameError: name 'n' is not defined
# >> error:: NameError: name 'k' is not defined

# > sema: nested function
# >> code
def fun():
    def inner(b: i32) -> i32:
        return b
    return inner(1)
# <<

# >> type:: () -> i32

# > sema: varargs
# >> code
def fun(*args, **kwargs):
    return args
# <<

# >> type:: () -> Array[None]

# > sema: annotated varargs
# >> code
def fun(*args: i32, **kwargs: f64):
    return args
# <<

# >> type:: () -> Array[i32]


# > 
# >> code
def f(x: i32) -> None:
    pass
def g(x: i32) -> None:
    return 1
def h(x: list[None]) -> None:
    return None
a: None = f(1)
# <<

# >> error:: TypeError: expression `1` of type `i32` is not compatible with type `None`


# > 
# >> code
def first() -> i32:
    return second() + Later().v + gen_sum()
def second() -> i32:
    return "s"
x = third()
def third() -> i32:
    return 1
class Later:
    def __init__(self):
        self.v = 2
def gen() -> i32:
    yield 1
def gen_sum() -> i32:
    total = 0
    for v in gen():
        total += v
    return total
# <<

# >> error:: TypeError: expression `"s"` of type `str` is not compatible with type `i32`
# >> error:: NameError: name 'third' is not defined


# > 
# >> code
def ok(f):
    return f
def two(a, b):
    return a
@ok
def g(x: i32) -> i32:
    return x
@two
def h(x: i32) -> i32:
    return x
@two
class C:
    pass
# <<

# >> error:: TypeError: two() takes 2 positional arguments but 1 was given
# >> error:: TypeError: two() takes 2 positional arguments but 1 was given


# > 
# >> code
def twice(f: Callable[[i32], i32], x: i32) -> i32:
    a: i32 = f(f(x))
    b = f("s")
    return a
def inc(x: i32) -> i32:
    return x + 1
def name(x: str) -> str:
    return x
def deco(f: Callable[[i32], i32]) -> Callable[[i32], i32]:
    return f
@deco
def ok(x: i32) -> i32:
    return x
@deco
def wrong(x: str) -> str:
    return x
y: i32 = twice(inc, 1)
z = twice(name, 1)
# <<

# >> error:: TypeError: expression `f("s")` of type `(str) -> i32` is not compatible with expression `f` of type `(i32) -> i32`
# >> error:: TypeError: decorator deco expects `(i32) -> i32`, got `(str) -> str`
# >> error:: TypeError: expression `twice(name, 1)` of type `((str) -> str, i32) -> i32` is not compatible with expression `twice` of type `((i32) -> i32, i32) -> i32`


# > sema: Callable[..., R]: the arguments are not known (the call is not checked), the return type is
# >> code
def run(f: Callable[..., i32]) -> i32:
    return f(1, 2, 3)

def any_call(f: Callable[..., i32]) -> i32:
    return f("a", 1.0)

run(lambda a, b: a + b)
run(lambda: 1)
any_call(lambda: 1)
any_call(lambda a, b: a)
# <<


# > sema: the classes sema does not model (type, super, property, ...) answer every attribute
# >> code
def fun(t: type, s: super, p: property, m: memoryview, sl: slice) -> i32:
    return len(t.__name__) + len(s.__class__.__doc__) + len(p.fget) + len(m) + len(sl.start)
# <<


# > sema: the type parameters are names of the function
# >> code
def first[T](xs: list[T]) -> T:
    return xs[0]

def ident[T: i32, *Ts, **P](x: T) -> T:
    y: T = x
    return y
# <<


# > sema: a decorated function is what the decorator returns (a wrapper taking *args)
# >> code
def deco(fn):
    def wrapper(*args, **kwargs):
        return fn(*args, **kwargs)
    return wrapper

@deco
def greet(name):
    return "hi " + name

def counter():
    def inc(step=1):
        return step
    return inc

class Temperature:
    def __init__(self):
        self._c = 0

    @property
    def celsius(self) -> i32:
        return self._c

    @celsius.setter
    def celsius(self, value):
        self._c = value

    @deco
    def scaled(self, k):
        return k

g = greet("bob", "extra")
c = counter()
c()
c(5)
c(1, 2)
t = Temperature()
t.celsius = 25
d: i32 = t.celsius
s = t.scaled(1, 2, 3)
# <<

# >> error:: TypeError: c() takes 1 positional argument but 2 were given


# > sema: duplicate argument
# >> code
def fun(a, b, *, a):
    pass
# <<

# >> error:: SyntaxError: duplicate argument 'a' in function definition


# > sema: duplicate type parameter
# >> code
def fun[T, T](a: T) -> T:
    return a
# <<

# >> error:: SyntaxError: duplicate type parameter 'T'
