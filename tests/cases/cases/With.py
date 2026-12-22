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

with Ctx() as v:
    pass
# <<

# >> type:: i32
