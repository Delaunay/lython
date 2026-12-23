# version=2
# > 
# >> code
# comment before
def fun(a: i32) -> i32:   # after the signature
    # inside the body
    b: str = a   # after a statement
    return a
# <<

# >> error:: TypeError: expression `b` of type `str` is not compatible with expression `a` of type `i32`
