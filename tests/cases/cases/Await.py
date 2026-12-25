# version=2
# > 
# >> code
await a# <<

# >> error:: SyntaxError: 'await' outside function
# >> error:: NameError: name 'a' is not defined



# > 
# >> code
async def g() -> i32:
    return 1
async def f() -> i32:
    return await g()
def h():
    return await g()
# <<

# >> error:: SyntaxError: 'await' outside async function


# > sema: await in a class body
# >> code
class A:
    await x
# <<

# >> error:: SyntaxError: 'await' outside function
# >> error:: NameError: name 'x' is not defined


# > sema: a lambda is not async
# >> code
async def fun(x):
    return lambda: await x
# <<

# >> error:: SyntaxError: 'await' outside async function


# > sema: await in the first iterable of a comprehension runs in the enclosing function
# >> code
def fun(x):
    return [y for y in await x]
# <<

# >> error:: SyntaxError: 'await' outside async function


# > sema: await in a generator expression makes an async generator
# >> code
def fun(xs):
    return (await x for x in xs)
# <<


# > sema: await in a comprehension of an async function
# >> code
async def fun(xs, ys):
    return [[await x for x in xs] for y in ys]
# <<
