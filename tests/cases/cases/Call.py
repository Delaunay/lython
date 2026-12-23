# version=2
# > 
# >> code
fun(a, b, c=d)# <<

# >> error:: NameError: name 'fun' is not defined
# >> error:: fun is not callable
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
# >> error:: fun is not callable

# > call is already SSA
# >> code
fun(1, 2, 3, a, b, c)# <<

# >> SSA
fun(1, 2, 3, a, b, c)# <<

# >> error:: NameError: name 'fun' is not defined
# >> error:: fun is not callable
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
