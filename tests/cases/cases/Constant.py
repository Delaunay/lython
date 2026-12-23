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


# > 
# >> code
def fun() -> f64:
    return .5 + .25e2 + 1.
# <<


# > 
# >> code
def fun() -> str:
    return r"\d+\n" + 'single' + u"u"
# <<


# > 
# >> code
def fun() -> i32:
    return 0xff + 0o17 + 0b101 + 1_000_000
# <<


# > 
# >> code
def fun():
    return b"ab\x00\n" + rb"\d"
# <<


# > 
# >> code
def fun():
    return 123456789012345678901234567890 + 0xffffffffffffffffffff
# <<


# > 
# >> code
def fun():
    return .5j + 2J
# <<


# > 
# >> code
def fun() -> str:
    r"""raw docstring \d"""
    return '''triple "single"'''
# <<



# > 
# >> code
def fun() -> str:
    return "implicit" ' concat' r"\d"
# <<
