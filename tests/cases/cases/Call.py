# version=2
# > 
# >> code
fun(a, b, c=d)# <<

# >> error:: NameError: name 'fun' is not defined
# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'd' is not defined

# > Function calls function
# >> code
def myfunction(a: f64, b: f64) -> f64:
    return a + b

def fun():
    return myfunction(1.0, 2.0)
# <<

# >> call
fun()# <<


# > call with nested expressions
# >> code
fun(1 + 2, sum([1, 2, 3]))# <<

# >> SSA
LY_0:  = 1 + 2
LY_1:  = [1, 2, 3]
LY_2:  = sum(LY_1)
fun(LY_0, LY_2)# <<

# >> error:: NameError: name 'fun' is not defined

# > call is already SSA
# >> code
fun(1, 2, 3, a, b, c)# <<

# >> SSA
fun(1, 2, 3, a, b, c)# <<

# >> error:: NameError: name 'fun' is not defined
# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined



# > 
# >> code
class Sized:
    def __len__(self) -> i32:
        return 1
def use(xs: list[f64], d: dict[str, i32], s: str, z: Sized) -> f64:
    a: i32 = len(xs) + len(d) + len(s) + len(z)
    b: f64 = sum(xs)
    c: f64 = max(xs) + min(1.0, 2.0)
    for i in range(1, 10, 2):
        e: i32 = i
    for j, v in enumerate(xs):
        k: i32 = j
        w: f64 = v
    for p, q in zip(xs, s):
        r: str = q
    print(a, b, sep=", ")
    t: list[f64] = sorted(xs)
    n: i32 = round(2.5) + ord("a") + abs(-3)
    y: bool = isinstance(xs, list) and any(xs)
    g: f64 = f64(2) + 1.0
    u: str = str(a) + repr(b)
    bad1 = len(1)
    bad2 = range(1.5)
    bad3 = range()
    bad4 = range(1, 2, 3, 4)
    bad5: str = sum(xs)
    return b
# <<

# >> error:: TypeError: object of type 'i32' has no len()
# >> error:: TypeError: 'f64' object cannot be interpreted as an integer
# >> error:: TypeError: range expected at least 1 argument, got 0
# >> error:: TypeError: range expected at most 3 arguments, got 4
# >> error:: TypeError: expression `bad5` of type `str` is not compatible with expression `sum(xs)` of type `f64`

# > builtins.pyi: keyword arguments, number of arguments, methods as values
# >> code
def use(xs: list[i32], s: str) -> None:
    print(xs, s, sep=", ", end="\n")
    ys: list[i32] = sorted(xs, reverse=True)
    n: int = len(xs)
    f = xs.append
    f(1)
    m: i32 = max(xs, key=abs)
    pairs: dict[str, i32] = dict(zip(["a"], xs))
    bad1 = print(xs, sepp=",")
    bad2 = len(xs, s)
    bad3 = xs.append()
    bad4 = sorted(xs, True)
    bad5 = s.split(",", maxsplit=1, other=2)
    bad6 = len(5)
    bad7 = iter(3)
# <<

# >> error:: TypeError: print() got an unexpected keyword argument 'sepp'
# >> error:: TypeError: len expected at most 1 argument, got 2
# >> error:: TypeError: list.append expected at least 1 argument, got 0
# >> error:: TypeError: sorted expected at most 1 argument, got 2
# >> error:: TypeError: str.split() got an unexpected keyword argument 'other'
# >> error:: TypeError: object of type 'i32' has no len()
# >> error:: TypeError: 'i32' object is not iterable

# > the arguments of the functions of the program: keywords, defaults, variadic arguments
# >> code
def f(a: i32, b: i32 = 2, *args: i32, c: i32, **kwargs: i32) -> i32:
    return a + b + c

def g(a, /, b):
    return a

ok1 = f(1, c=3)
ok2 = f(1, 2, 3, 4, c=3, d=5)
ok3 = g(1, b=2)
bad1 = f(1)
bad2 = f(c=1)
bad3 = g(a=1, b=2)
bad4 = g(1, 2, 3)
bad5 = f(1, 2, c=3, b=4)
# <<

# >> error:: TypeError: f() missing 1 required keyword-only argument: 'c'
# >> error:: TypeError: f() missing 1 required positional argument: 'a'
# >> error:: TypeError: g() missing 1 required positional argument: 'a'
# >> error:: TypeError: g() got an unexpected keyword argument 'a'
# >> error:: TypeError: g() takes 2 positional arguments but 3 were given
# >> error:: TypeError: f() got multiple values for argument 'b'


# > sema: keyword argument repeated
# >> code
def fun(f):
    return f(a=1, a=2)
# <<

# >> error:: SyntaxError: keyword argument repeated: a
