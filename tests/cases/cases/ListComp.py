# version=2
# > 
# >> code
[a for a in b if a > c]# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined


# > 
# >> code
def fun(b: i32) -> list[i32]:
    return [a for a in range(10) if a > b]
# <<

# >> call
fun(2)# <<



# > sema: asynchronous comprehension outside of an async function
# >> code
def fun(xs):
    return [x async for x in xs]
# <<

# >> error:: SyntaxError: asynchronous comprehension outside of an asynchronous function


# > sema: an await makes the comprehension asynchronous
# >> code
def fun(xs):
    return [await x for x in xs]
# <<

# >> error:: SyntaxError: asynchronous comprehension outside of an asynchronous function


# > sema: an asynchronous comprehension makes the enclosing comprehension asynchronous
# >> code
def fun(xs, ys):
    return [[await x for x in xs] for y in ys]
# <<

# >> error:: SyntaxError: asynchronous comprehension outside of an asynchronous function


# > sema: an asynchronous comprehension inside a generator expression
# >> code
def fun(xs, ys):
    return ([x async for x in xs] for y in ys)
# <<


# > sema: an asynchronous generator expression inside a comprehension
# >> code
def fun(xs, ys):
    return [(await x for x in xs) for y in ys]
# <<


# > sema: asynchronous comprehension in a class body
# >> code
async def fun(xs):
    class A:
        ys = [x async for x in xs]
# <<

# >> error:: SyntaxError: asynchronous comprehension outside of an asynchronous function


# > sema: yield inside a list comprehension
# >> code
def fun(xs):
    return [(yield x) for x in xs]
# <<

# >> error:: SyntaxError: 'yield' inside list comprehension


# > sema: the iteration variable cannot be assigned by a walrus
# >> code
def fun(xs):
    return [(x := 1) for x in xs]
# <<

# >> error:: SyntaxError: assignment expression cannot rebind comprehension iteration variable 'x'


# > sema: no walrus in the iterable of a comprehension
# >> code
def fun():
    return [x for x in (y := [1])]
# <<

# >> error:: SyntaxError: assignment expression cannot be used in a comprehension iterable expression


# > sema: no walrus in a comprehension of a class body
# >> code
def fun(xs):
    class A:
        ys = [(y := x) for x in xs]
# <<

# >> error:: SyntaxError: assignment expression within a comprehension cannot be used in a class body


# > sema: cannot assign to a call in a comprehension
# >> code
def fun(xs, f):
    return [1 for f() in xs]
# <<

# >> error:: SyntaxError: cannot assign to function call
