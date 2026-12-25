# version=2
# > 
# >> code
del a, b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > 
# >> code
def fun(a: i32, b: i32):
    del a, b
# <<

# >> call
fun(1, 2)# <<



# > sema: cannot delete a call
# >> code
def fun(f):
    del f()
# <<

# >> error:: SyntaxError: cannot delete function call


# > sema: cannot delete a literal in a tuple
# >> code
def fun(a):
    del (a, 1)
# <<

# >> error:: SyntaxError: cannot delete literal
