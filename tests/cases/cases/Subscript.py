# version=2
# > 
# >> code
a[b]# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > 
# >> code
def fun(a: list[i32]) -> i32:
    return a[0]
# <<

# >> call
fun([1, 2])# <<

# > sema: array index
# >> code
x = [1, 2]
y = x[0]
# <<

# >> type:: i32

# > sema: tuple constant index
# >> code
x = 1, "a"
y = x[1]
# <<

# >> type:: str

# > sema: tuple negative constant index
# >> code
x = 1, "a"
y = x[- 2]
# <<

# >> type:: i32

# > sema: tuple index out of range
# >> code
x = 1, "a"
y = x[- 3]
# <<

# >> error:: IndexError: tuple index out of range
