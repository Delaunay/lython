# version=2
# > 
# >> code
yield from a# <<

# >> error:: SyntaxError: 'yield' outside function
# >> error:: NameError: name 'a' is not defined



# > 
# >> code
def inner() -> i32:
    yield 1
def outer() -> i32:
    yield from inner()
    yield from [1, 2]
def bad() -> str:
    yield from [1, 2]
# <<

# >> error:: TypeError: expression `[1, 2]` of type `i32` is not compatible with type `str`


# > sema: yield from in an async function
# >> code
async def fun(xs):
    yield from xs
# <<

# >> error:: SyntaxError: 'yield from' inside async function
