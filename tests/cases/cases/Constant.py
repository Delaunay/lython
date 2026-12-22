# version=2
# > 
# >> code
1# <<

# > 
# >> code
2.1# <<

# > 
# >> code
"str"# <<

# > 
# >> code
None# <<

# > 
# >> code
True# <<

# > 
# >> code
False# <<


# > 
# >> code
def fun():
    return 1
# <<

# >> call
fun()# <<

# > 
# >> code
def fun():
    return 2.1
# <<

# >> call
fun()# <<

# > 
# >> code
def fun():
    return None
# <<

# >> call
fun()# <<

# > 
# >> code
def fun():
    return True
# <<

# >> call
fun()# <<

# > 
# >> code
def fun():
    return False
# <<

# >> call
fun()# <<


# > 
# >> code
def fun() -> str:
    return "a\nb\tc \\ \x01"
# <<


# > 
# >> code
def fun() -> str:
    return 'say "hi"'
# <<


# > 
# >> code
def fun() -> str:
    return "it's"
# <<


# > 
# >> code
def fun() -> f64:
    return 1e+20
# <<


# > 
# >> code
def fun() -> f64:
    return 1.5e-05
# <<


# > 
# >> code
def fun() -> f64:
    return 3.141592653589793
# <<


# > 
# >> code
def fun() -> i64:
    return 3000000000
# <<


# > 
# >> code
def fun():
    return ...
# <<


# > 
# >> code
def fun():
    return 2j
# <<


# > 
# >> code
def fun() -> str:
    """doc with \"quotes\" and \\ backslash"""
    return "x"
# <<

