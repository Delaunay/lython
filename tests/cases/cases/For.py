# version=2
# > 
# >> code
for a in b:
    a
    b
    c
else:
    pass
# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined
# > 
# >> code
for a, (b, c), d in b:
    pass
# <<

# >> error:: NameError: name 'b' is not defined


# > 
# >> code
def fun(a: Any) -> i32:
    acc = 0
    for a in range(10):
        acc += a
    else:
        pass
    return acc
# <<

# >> call
fun()# <<

# > 
# >> code
def fun():
    for a, (b, c), d in b:
        pass
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'b' is not defined

# > sema: for over array
# >> code
x = [1, 2]
for i in x:
    pass
# <<

# >> type:: i32

# > sema: for over dict keys
# >> code
x = {"a": 1.0}
for k in x:
    pass
# <<

# >> type:: str

# > sema: for unpacking
# >> code
for a, b in [(1, 2.0)]:
    pass
# <<

# >> type:: f64

# > iterate over an unparenthesized tuple
# >> code
def fun() -> i32:
    s = 0
    for x in 1, 2:
        s += x
    return s
# <<

# >> call
fun()# <<


# > sema: async for outside of an async function
# >> code
def fun(xs):
    async for x in xs:
        pass
# <<

# >> error:: SyntaxError: 'async for' outside async function


# > sema: cannot assign to a call in a for target
# >> code
def fun(xs, f):
    for f() in xs:
        pass
# <<

# >> error:: SyntaxError: cannot assign to function call


# > sema: one name, one type: the target of a `for` is a binding of the name, the name keeps the
# type of its first binding and a value of another type is an error (`Any` opts out)
# >> code
def fun(xs):
    x: Any = 1
    for x in xs:
        pass
    x = "s"
# <<

# >> error:: TypeError: 'x' redeclared as str, was Any at line 2
