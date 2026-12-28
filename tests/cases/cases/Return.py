# version=2
# > 
# >> code
return a# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return 1, 2# <<

# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return a + b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
return p.x + p.y# <<

# >> error:: NameError: name 'p' is not defined
# >> error:: NameError: name 'p' is not defined
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
def fun(a: i32) -> i32:
    return a
# <<

# >> call
fun()# <<

# > 
# >> code
def fun() -> Tuple[i32, i32]:
    return 1, 2
# <<

# >> call
fun()# <<

# > 
# >> code
def fun() -> i32:
    return 1 + 2
# <<

# >> call
fun()# <<

# > sema: return type mismatch
# >> code
def fun() -> i32:
    return 1.0
# <<

# >> error:: TypeError: expression `1.0` of type `f64` is not compatible with type `i32`
# >> type:: () -> i32

# > sema: deduced return type
# >> code
def fun(a: i32):
    return a
# <<

# >> type:: (i32) -> i32


# > 
# >> code
class Fail:
    pass
def missing(x: i32) -> i32:
    if x > 0:
        return 1
def all_paths(x: i32) -> i32:
    if x > 0:
        return 1
    elif x < 0:
        return -1
    else:
        return 0
def raises(x: i32) -> i32:
    if x > 0:
        return 1
    raise Fail()
def forever(x: i32) -> i32:
    while True:
        x += 1
def loop_break(x: i32) -> i32:
    while True:
        break
def handled(x: i32) -> i32:
    try:
        return 1
    except Fail:
        return 2
def matched(x: i32) -> i32:
    match x:
        case 1:
            return 1
        case _:
            return 2
def stub(x: i32) -> i32:
    ...
def mixed(x: i32):
    if x > 0:
        return 1
    return "a"
def falls(x: i32):
    if x > 0:
        return 1
def same(x: i32):
    if x > 0:
        return 1
    return 2
def disagrees(x: i32):
    if x > 0:
        return 1
    return None
def only_none(x: i32):
    if x > 0:
        return None
    return None
def exits(x: i32) -> i32:
    if x > 0:
        return 1
    exit(1)
def exits_unannotated(x: i32):
    if x > 0:
        return 1
    exit(1)
def agrees(x: i32):
    if x > 0:
        return 1
    return 2
a: i32 = same(1)
b: str = mixed(1)
c: i32 = falls(1)
d1: str = disagrees(1)
d2: str = only_none(1)
e: i32 = exits(1)
e2: i32 = exits_unannotated(1)
def passthrough(x):
    return x
d: i32 = passthrough(1)
# <<

# >> error:: TypeError: missing return statement in missing (declared to return `i32`)
# >> error:: TypeError: missing return statement in loop_break (declared to return `i32`)
# >> error:: TypeError: expression `d1` of type `str` is not compatible with expression `disagrees(1)` of type `i32`

# > sema: the returns disagree (1 and None): the type is unknown, not a union
# >> code
def disagrees(x: i32):
    if x > 0:
        return 1
    return None
# <<

# > sema: every return is None
# >> code
def only_none(x: i32):
    if x > 0:
        return None
    return None
# <<

# >> type:: (i32) -> None

# > sema: the returns agree, the type is deduced; `exit` at the end of the body is not a return
# >> code
def agrees(x: i32):
    if x > 0:
        return 1
    return 2
def exits_unannotated(x: i32):
    if x > 0:
        return 1
    exit(1)
# <<

# >> type:: (i32) -> i32
# >> type:: (i32) -> i32


# > sema: return in a class body
# >> code
def fun():
    class A:
        return 1
# <<

# >> error:: SyntaxError: 'return' outside function


# > sema: return with a value in an async generator
# >> code
async def fun():
    return 2
    yield 1
# <<

# >> error:: SyntaxError: 'return' with value in async generator


# > sema: bare return in an async generator
# >> code
async def fun():
    yield 1
    return
# <<
