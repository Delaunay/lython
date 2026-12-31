# version=2
# > 
# >> code
a = b# <<

# >> error:: NameError: name 'b' is not defined

# > 
# >> code
a, b = c# <<

# >> error:: NameError: name 'c' is not defined

# > 
# >> code
a = 1# <<

# >> type
i32# <<

# > 
# >> code
a = 1.0# <<

# >> type
f64# <<

# > 
# >> code
a = "str"# <<

# >> type
str# <<

# > 
# >> code
a = [1, 2]# <<

# >> type
Array[i32]# <<

# > 
# >> code
a = [1.0, 2.0]# <<

# >> type
Array[f64]# <<

# > 
# >> code
a = ["1", "2"]# <<

# >> type
Array[str]# <<

# > 
# >> code
a = {1, 2}# <<

# >> type
Set[i32]# <<

# > 
# >> code
a = {1.0, 2.0}# <<

# >> type
Set[f64]# <<

# > 
# >> code
a = {"1", "2"}# <<
# >> type:: Set[str]

# > Dict[i32, i32]
# >> code
a = {1: 1, 2: 2}# <<
# >> type:: Dict[i32, i32]

# > Dict[i32, f64]
# >> code
a = {1: 1.0, 2: 2.0}# <<
# >> type:: Dict[i32, f64]

# > Dict
# >> code
a = {"1": 1, "2": 2}# <<
# >> type:: Dict[str, i32]

# > Tuple
# >> code
a = 1, 2.0, "str"# <<
# >> type:: Tuple[i32, f64, str]

# > case: VM_assign
# >> code
def fun(a: i32) -> i32:
    b = 3
    b = a * b
    return b
# <<


# >> call:: fun(2)
# >> result:: 6


# > 
# >> code
def fun(b: i32) -> i32:
    a = b
    return a
# <<

# >> call
fun(1)# <<

# > 
# >> code
def fun(c: Tuple[i32, i32]) -> i32:
    a, b = c
    return a
# <<

# >> call
fun((1, 2))# <<

# > 
# >> code
def fun() -> i32:
    a = 1
    return a
# <<

# >> call
fun()# <<

# >> result
i32# <<


# > 
# >> code
def fun():
    a = 1.0
    return a
# <<

# >> call
fun()# <<

# >> result
f64# <<

# > sema: tuple unpacking
# >> code
a, b = 1, 2.0
# <<

# >> type:: f64

# > sema: nested unpacking
# >> code
a, (b, c) = 1, (2.0, "s")
# <<

# >> type:: str

# > sema: starred unpacking
# >> code
a, *b = 1, 2, 3
# <<

# >> type:: Array[i32]

# > sema: unpacking count mismatch
# >> code
a, b = 1, 2, 3
# <<

# >> error:: ValueError: expected 2 values to unpack, got 3
# >> type:: i32

# > sema: chained assignment
# >> code
a = b = 1
# <<

# >> type:: i32


# > sema: one name, one type: the first binding fixes the type of the name, a later binding of
# another type is an error (`Any` opts out). The report is the only diagnostic of the name: one
# report per name of the scope, the uses of it are not reported again
# >> code
x: i32 = 1
x = 2
x = "s"
x = 1.5
len = 3
y = 1
y = "s"
z = y
def fun(a: i32) -> i32:
    x: Any = "local"
    x = 1.5
    total = 0
    for total in range(3):
        pass
    for total in "ab":
        pass
    ys = [x for x in range(2)]
    return a
class A:
    x = "attr"
# <<

# >> error:: TypeError: 'x' is i32, it cannot be a str; annotate it Any to allow both
# >> error:: TypeError: 'y' is i32, it cannot be a str; annotate it Any to allow both


# > sema: cannot assign to a call
# >> code
def fun(f):
    f() = 1
# <<

# >> error:: SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='?


# > sema: cannot assign to a literal in a list
# >> code
def fun(a, x):
    [a, 1] = x
# <<

# >> error:: SyntaxError: cannot assign to literal


# > sema: cannot assign to None
# >> code
None = 1
# <<

# >> error:: SyntaxError: cannot assign to None


# > sema: cannot assign to a conditional expression
# >> code
def fun(a, b, c):
    a if b else c = 1
# <<

# >> error:: SyntaxError: cannot assign to conditional expression here. Maybe you meant '==' instead of '='?


# > sema: `f() = 1 if c else 2` also gets the suggestion (the value is an operand)
# >> code
def fun(f, x):
    f() = x if True else 1
# <<

# >> error:: SyntaxError: cannot assign to function call here. Maybe you meant '==' instead of '='?
