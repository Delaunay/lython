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


# > sema: a generator expression is a generator[T], its elements are what it yields
# >> code
def fun(b: i32):
    g = (a for a in range(10) if a > b)
    return len(list(g))
# <<

# >> call
fun(2)# <<
# >> result:: 7


# > sema: the object types of builtins.pyi (range, generator[T], coroutine[T], dict views) are types: they annotate the values they type
# >> code
def fun(r: range, g: generator[i32], c: coroutine[i32], k: dict_keys[str], v: dict_values[i32], i: dict_items[tuple[str, i32]]) -> i32:
    return len(r) + len(k) + len(v) + len(i) + next(iter(g)) + len(list(k))
# <<
