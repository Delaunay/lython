# version=2
# > 
# >> code
global a# <<


# > 
# >> code
a: i32 = 1
def fun():
    global a
    a += 1
    return a
# <<

# >> call
fun()# <<

# > sema: global declared before its definition
# >> code
def fun():
    global b
    b = 1
    return b
# <<

# >> call
fun()# <<


# > 
# >> code
a: i32 = 1
def fun():
    global a
    a = "s"
    a = 2
    return a
# <<

# >> error:: TypeError: expression `a` of type `i32` is not compatible with expression `"s"` of type `str`


# > 
# >> code
x: i32 = 1
def f():
    print(x)
    global x
def g():
    x = 1
    global x
def h():
    global x
    x = 2
def outer():
    y = 1
    def inner():
        print(y)
        nonlocal y
# <<

# >> error:: SyntaxError: name 'x' is used prior to global declaration
# >> error:: SyntaxError: name 'x' is assigned to before global declaration
# >> error:: SyntaxError: name 'y' is used prior to nonlocal declaration


# > 
# >> code
def setup():
    global counter
    counter = 0
def bump():
    global counter
    counter = counter + 1
def param(x):
    global x
def first() -> i32:
    return second() + helper()
def helper():
    return Later().value
def second():
    return 2
class Later:
    def __init__(self):
        self.value = 1
def broken():
    return missing_name
# <<

# >> error:: SyntaxError: name 'x' is parameter and global
# >> error:: NameError: name 'missing_name' is not defined


# > sema: global and nonlocal
# >> code
def fun():
    x = 1
    def g():
        global x
        nonlocal x
# <<

# >> error:: SyntaxError: name 'x' is nonlocal and global


# > sema: a module variable only a global statement declares
# >> code
def setup():
    global counter
    counter = 0
def read() -> i32:
    return counter + 1
def bad() -> str:
    return counter
# <<

# >> error:: TypeError: expression `counter` of type `i32` is not compatible with type `str`


# > sema: a module variable declared global is bound once with one type
# >> code
def setup():
    global counter
    counter = 0
def other():
    global counter
    counter = "s"
# <<

# >> error:: TypeError: expression `counter` of type `i32` is not compatible with expression `"s"` of type `str`


# > sema: a module variable a global statement declares keeps its type after a del
# >> code
gd = 1
def declared():
    global gd
    del gd
def reader() -> str:
    return gd
def declared_again():
    global gd
    gd = "s"
# <<

# >> error:: TypeError: expression `gd` of type `i32` is not compatible with type `str`
# >> error:: TypeError: expression `gd` of type `i32` is not compatible with expression `"s"` of type `str`


# > sema: a nonlocal name keeps its type after a del
# >> code
def outer():
    q = 1
    def inner():
        nonlocal q
        del q
    def reader() -> str:
        return q
    q = "s"
# <<

# >> error:: TypeError: expression `q` of type `i32` is not compatible with type `str`
# >> error:: TypeError: 'q' is i32, it cannot be a str; annotate it Any to allow both


# > sema: the variable of a comprehension is not the global of the enclosing function
# >> code
def shadow():
    global shadowed
    shadowed = 1
    return [shadowed for shadowed in ["a"]]
# <<


# > sema: a module variable a function binds first is typed by that binding
# >> code
def declares():
    global shared
    shared = 1
shared = "s"
def reader() -> str:
    return shared
# <<

# >> error:: TypeError: 'shared' is i32, it cannot be a str; annotate it Any to allow both
# >> error:: TypeError: expression `shared` of type `i32` is not compatible with type `str`


# > sema: an annotated name cannot be global
# >> code
x = 1
def fun():
    global x
    x: int = 2
# <<

# >> error:: SyntaxError: annotated name 'x' can't be global


# > sema: global after an annotation
# >> code
x = 1
def fun():
    x: int = 2
    global x
# <<

# >> error:: SyntaxError: annotated name 'x' can't be global
