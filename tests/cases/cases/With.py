# version=2
# > 
# >> code
with a as b, c as d:
    pass
# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'c' is not defined
# > 
# >> code
with a as b, c as d:
    e = b + d
    e = b + d
    e = b + d
# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'c' is not defined


# > 
# >> code
def fun(a: int, c: int):
    with a as b, c as d:
        pass
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'int' is not defined
# >> error:: TypeError: expression `int` is not compatible with type `Type`
# >> error:: NameError: name 'int' is not defined
# >> error:: TypeError: expression `int` is not compatible with type `Type`

# > 
# >> code
def fun():
    with a as b, c as d:
        e = b + d
        e = b + d
        e = b + d
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'c' is not defined

# > sema: with uses __enter__
# >> code
class Ctx:
    def __enter__(self) -> i32:
        return 1
    def __exit__(self, t, v, tb):
        return None

with Ctx() as v:
    pass
# <<

# >> type:: i32


# > 
# >> code
class Ctx:
    def __enter__(self) -> i32:
        return 1
    def __exit__(self, t, v, tb):
        return None
class NoExit:
    def __enter__(self) -> i32:
        return 1
class BadExit:
    def __enter__(self) -> i32:
        return 1
    def __exit__(self):
        return None
def use(a: Ctx, b: NoExit, c: BadExit):
    with a as x:
        y: str = x
    with b:
        pass
    with c:
        pass
# <<

# >> error:: TypeError: expression `y` of type `str` is not compatible with expression `x` of type `i32`
# >> error:: TypeError: 'NoExit' object does not support the context manager protocol
# >> error:: TypeError: BadExit.__exit__() takes 1 positional arguments but 4 were given
