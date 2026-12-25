# version=2
# > 
# >> code
+a# <<

# >> error:: NameError: name 'a' is not defined
# > 
# >> code
-a# <<

# >> error:: NameError: name 'a' is not defined
# > 
# >> code
~a# <<

# >> error:: NameError: name 'a' is not defined
# > 
# >> code
not a# <<

# >> error:: NameError: name 'a' is not defined


# > 
# >> code
def fun(a: i32) -> i32:
    return +a
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: i32) -> i32:
    return -a
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: i32) -> i32:
    return ~a
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: i32) -> i32:
    return not a
# <<

# >> call
fun()# <<


# > case: VM_assert_True
# >> code
def fun(a: i32) -> i32:
    return -a
# <<


# >> call
fun(-1)# <<


# >> result
1# <<


