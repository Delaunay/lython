# version=2
# > 
# >> code
{a for a in b if a > c}# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined


# > 
# >> code
def fun(b: i32):
    return {a for a in range(10) if a > b}
# <<

# >> call
fun(2)# <<



# > sema: yield inside a set comprehension
# >> code
def fun(xs):
    return {(yield x) for x in xs}
# <<

# >> error:: SyntaxError: 'yield' inside set comprehension
