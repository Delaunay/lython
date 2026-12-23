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
