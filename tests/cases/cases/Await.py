# version=2
# > 
# >> code
await a# <<

# >> error:: SyntaxError: 'await' outside async function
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
