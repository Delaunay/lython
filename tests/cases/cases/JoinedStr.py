# version=2
# > 
# >> code
a = f"str1 {b:4d}"# <<

# >> error:: NameError: name 'b' is not defined

# > 
# >> code
a = f"str1 {b:{s}d}"# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 's' is not defined
# > 
# >> code
a = f"str1 {{ {b:{s}d} }}"# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 's' is not defined

# > 
# >> code
def fun(a: str, w: i32) -> str:
    return f"{a!r} {a!s:>10} {a!a}"
# <<


# > 
# >> code
def fun(a: f64, w: i32) -> str:
    return f"{a:{w}} {a:{w}.2f}"
# <<


# > 
# >> code
def fun(a: i32) -> str:
    return f"{{a}} \t \"{a}\""
# <<

