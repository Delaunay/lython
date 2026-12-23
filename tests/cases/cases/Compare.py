# version=2
# > 
# >> code
a < b > c != d# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for Lt: 'None' and 'None'
# >> error:: NameError: name 'c' is not defined
# >> error:: TypeError: unsupported operand type(s) for Gt: 'None' and 'None'
# >> error:: NameError: name 'd' is not defined
# >> error:: TypeError: unsupported operand type(s) for NotEq: 'None' and 'None'
# > 
# >> code
a not in b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for NotIn: 'None' and 'None'
# > 
# >> code
a in b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for In: 'None' and 'None'
# > 
# >> code
a is b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for Is: 'None' and 'None'
# > 
# >> code
a is not b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for IsNot: 'None' and 'None'


# > case: VM_Compare_True
# >> code
def fun() -> bool:
    return 1 < 2 < 3 < 4 < 5
# <<

# >> call
fun()# <<

# >> results
True# <<


# > case: VM_Compare_False
# >> code
def fun() -> bool:
    return 1 > 2 > 3 > 4 > 5
# <<

# >> call
fun()# <<

# >> results
False# <<


# > 
# >> code
def fun(a: i32, b: i32, c: i32, d: i32) -> bool:
    return a < b > c != d
# <<

# >> call
fun()# <<


# > 
# >> code
def fun():
    return a not in b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for NotIn: 'None' and 'None'

# > 
# >> code
def fun():
    return a in b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for In: 'None' and 'None'

# > 
# >> code
def fun():
    return a is b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for Is: 'None' and 'None'

# > 
# >> code
def fun():
    return a is not b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for IsNot: 'None' and 'None'

# > Compare SSA
# >> code
e = a < b < c < d# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: TypeError: unsupported operand type(s) for Lt: 'None' and 'None'
# >> error:: NameError: name 'c' is not defined
# >> error:: TypeError: unsupported operand type(s) for Lt: 'None' and 'None'
# >> error:: NameError: name 'd' is not defined
# >> error:: TypeError: unsupported operand type(s) for Lt: 'None' and 'None'

# > sema: membership
# >> code
a = 1 in [1, 2]
# <<

# >> type:: bool

# > sema: membership type mismatch
# >> code
a = "a" in [1, 2]
# <<

# >> error:: TypeError: expression `"a"` of type `str` is not compatible with type `i32`
# >> type:: bool


# > case: VM_Compare_Is
# >> code
def fun(a: i32, b: i32) -> bool:
    return a is b and a is not b + 1
# <<

# >> call
fun(1, 1)# <<

# >> results
True# <<


# > case: VM_Compare_IsNot
# >> code
def fun(a: i32, b: i32) -> bool:
    return a is not b
# <<

# >> call
fun(1, 1)# <<

# >> results
False# <<
