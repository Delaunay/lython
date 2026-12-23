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
