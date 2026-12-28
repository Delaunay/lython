# version=2
# > 
# >> code
def fun():
    return x
# <<

# >> error:: NameError: name 'x' is not defined
# > 
# >> code
def fun(a: i32) -> i32:
    return a
x = fun(1)
# <<

# > 
# >> code
def fun(a: i32, b: i32 = 2, /, c: i32 = 4, *args, d: i32 = 4, **kwargs) -> i32:
    return a + b + c + d
# <<

# >> call
fun(5, 6, 9, 10, d=7, e=4)# <<

# >> result
(i32, i32, i32, i32) -> i32# <<

# > 
# >> code
def fun(a: i32) -> i32:
    return a
x: i32 = fun(1)
# <<

# > 
# >> code
def fun(a: i32) -> i32:
    return a
x = fun(1.0)
# <<

# >> error:: TypeError: expression `fun(1.0)` of type `(f64) -> i32` is not compatible with expression `fun` of type `(i32) -> i32`
# > 
# >> code
def fun(a: i32) -> i32:
    return a
x: f32 = fun(1)
# <<

# > 
# >> code
def fun(a: i32, b: f64) -> i32:
    return a
x: i32 = fun(b=1.0, a=1)
# <<

# > 
# >> code
def fun(a: i32 = 1, b: f64 = 1.1) -> i32:
    return a
x: i32 = fun()
# <<

# > 
# >> code
def fun(a: i32, b: f64 = 1.1) -> i32:
    return a
x: i32 = fun()
# <<

# >> error:: TypeError: fun() missing 1 required positional argument: 'a'






# > case: FunctionDef
# >> code
def fun(a: i32) -> i32:
    return a
# <<


# >> call
fun(1)# <<


# >> result
1# <<


# > case: FunctionDef_Add
# >> code
def fun(a: i32) -> i32:
    return a + 1
# <<


# >> call
fun(1)# <<


# >> result
2# <<


# > case: VM_FunctionDef_with_temporaries
# >> code
def fun(a: i32, b: i32) -> i32:
    b += 1
    if a == 0:
        return b
    return fun(a - 1, b)
# <<


# >> call
fun(10, 0)# <<


# >> result
11# <<


# > case: VM_FunctionDef_recursive
# >> code
def fun(a: i32) -> i32:
    if a == 0:
        return 0
    return fun(a - 1) + 1
# <<

# >> call
fun(10)# <<

# >> result
10# <<


# > sema: a function uses a class defined after it (a forward reference): the body is
# analysed at the end of the module, the class is typed
# >> code
def make() -> Point:
    return Point(1, 2)

def make_any():
    return Point(3, 4)

class Point:
    def __init__(self, x: i32, y: i32):
        self.x = x
        self.y = y

p = make()
q = make_any()
s: i32 = p.x + q.y
# <<

# > sema: the methods can use a class defined after the class
# >> code
class A:
    def make(self) -> B:
        return B()

class B:
    def __init__(self):
        self.v = 1

b = A().make()
n: i32 = b.v
# <<

# > sema: a nested function using a local of the enclosing function bound after it is a NameError
# >> code
def outer():
    def inner():
        return later
    later = 1
    return inner

f = outer()
# <<

# >> error:: NameError: name 'later' is not defined
