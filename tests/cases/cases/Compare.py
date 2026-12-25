# version=2
# > 
# >> code
a < b > c != d# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined
# >> error:: NameError: name 'd' is not defined
# > 
# >> code
a not in b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a in b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a is b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a is not b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined


# > case: VM_Compare_True
# >> code
def fun() -> bool:
    return 1 < 2 < 3 < 4 < 5
# <<

# >> call
fun()# <<

# >> result
True# <<


# > case: VM_Compare_False
# >> code
def fun() -> bool:
    return 1 > 2 > 3 > 4 > 5
# <<

# >> call
fun()# <<

# >> result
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

# > 
# >> code
def fun():
    return a in b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > 
# >> code
def fun():
    return a is b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > 
# >> code
def fun():
    return a is not b
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > Compare SSA
# >> code
e = a < b < c < d# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined
# >> error:: NameError: name 'd' is not defined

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

# >> result
True# <<


# > case: VM_Compare_IsNot
# >> code
def fun(a: i32, b: i32) -> bool:
    return a is not b
# <<

# >> call
fun(1, 1)# <<

# >> result
False# <<
