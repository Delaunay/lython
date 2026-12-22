# version=2
# > 
# >> code
return a# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return 1, 2# <<

# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return a + b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return p.x + p.y# <<

# >> error:: NameError: name 'p' is not defined
# >> error:: NameError: name 'p' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
def fun(a: i32) -> i32:
    return a
# <<

# >> call
fun()# <<

# > 
# >> code
def fun() -> Tuple[i32, i32]:
    return 1, 2
# <<

# >> call
fun()# <<

# > 
# >> code
def fun() -> i32:
    return 1 + 2
# <<

# >> call
fun()# <<

# > sema: return type mismatch
# >> code
def fun() -> i32:
    return 1.0
# <<

# >> error:: TypeError: expression `1.0` of type `f64` is not compatible with type `i32`
# >> type:: () -> i32

# > sema: deduced return type
# >> code
def fun(a: i32):
    return a
# <<

# >> type:: (i32) -> i32
