# version=2
# > 
# >> code
nonlocal a# <<

# >> error:: SyntaxError: nonlocal declaration not allowed at module level


# > 
# >> code
def fun():
    a: list = []
    def _():
        nonlocal a
        a.append(1)
    _()
    return a
# <<

# >> call
fun()# <<

# > sema: nonlocal needs a binding in an enclosing function
# >> code
a: i32 = 1
def fun():
    nonlocal a
    return a
# <<

# >> error:: SyntaxError: no binding for nonlocal 'a' found


# > 
# >> code
def outer() -> i32:
    x: i32 = 1
    def inner():
        nonlocal x
        x = 2.5
        x = 3
    inner()
    return x
# <<

# >> error:: TypeError: expression `x` of type `i32` is not compatible with expression `2.5` of type `f64`


# > sema: a parameter cannot be nonlocal
# >> code
def fun(x):
    nonlocal x
# <<

# >> error:: SyntaxError: name 'x' is parameter and nonlocal


# > sema: nonlocal in a class body
# >> code
def fun():
    x = 1
    class A:
        nonlocal x
        x = 2
    return x
# <<


# > sema: nonlocal in a class body of the module
# >> code
class A:
    nonlocal x
# <<

# >> error:: SyntaxError: no binding for nonlocal 'x' found


# > sema: an annotated name cannot be nonlocal
# >> code
def fun():
    x = 1
    def g():
        nonlocal x
        x: int = 2
# <<

# >> error:: SyntaxError: annotated name 'x' can't be nonlocal
