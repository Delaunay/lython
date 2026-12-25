# version=2
# > 
# >> code
(a for a in b if a > c)# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined


# > 
# >> code
def fun(b: i32) -> int:
    g = (a for a in range(10) if a > b)
    return sum(g)
# <<

# >> call
fun(2)# <<



# > sema: yield inside a generator expression
# >> code
def fun(xs):
    return ((yield x) for x in xs)
# <<

# >> error:: SyntaxError: 'yield' inside generator expression


# > sema: asynchronous generator expression at module level
# >> code
async def agen():
    yield 1
xs = (x async for x in agen())
# <<
