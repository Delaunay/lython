# version=2
# > 
# >> code
def fun(a: i32) -> i32:
    return a
fun(1)
fun("s")
1 + 2
undefined
# <<

# >> error:: TypeError: expression `fun("s")` of type `(str) -> i32` is not compatible with expression `fun` of type `(i32) -> i32`
# >> error:: NameError: name 'undefined' is not defined
