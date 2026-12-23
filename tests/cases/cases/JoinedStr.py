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


# > 
# >> code
def fun(x: i32) -> str:
    return f"{x=} { x = } {x=!s} {x=:>5} {x*2=}"
# <<


# > 
# >> code
def fun(x: i32) -> str:
    return f"""multi
line {x} "quoted" ""two"" """ + f'''{x!r}'''
# <<


# > 
# >> code
def fun(d: dict[str, i32], x: i32) -> str:
    return f"{d["k"]}" + f'{d['k']}' + f"{f"{x}"}" + rf'\d{x}' + F"" + f''
# <<



# > 
# >> code
def fun(x: i32) -> str:
    return "x=" f"{x}" ' ' rf'\d{x}' "end"
# <<


# > 
# >> code
def fun(x: i32, w: i32) -> str:
    return f"{x=:=^10}|{x:=^10}|{x!r:=>4}|{x + 1:=<{w}}|{(y := 3)}"
# <<
