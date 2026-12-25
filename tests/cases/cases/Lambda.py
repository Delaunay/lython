# version=2
# > 
# >> code
lambda a: b# <<

# >> error:: NameError: name 'b' is not defined


# > 
# >> code
fun = lambda a: a + 1
# <<

# >> call
fun()# <<




# > 
# >> code
generator = type((lambda: (yield))())
later = lambda: defined_after()
def defined_after() -> i32:
    return 1
# <<
