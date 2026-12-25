# version=2
# > 
# >> code
*a# <<

# >> error:: SyntaxError: can't use starred expression here
# >> error:: NameError: name 'a' is not defined


# > sema: a starred expression outside of a list, a tuple or a call
# >> code
def fun(a: list[i32]) -> list[i32]:
    return *a
# <<

# >> error:: SyntaxError: can't use starred expression here


# > sema: starred expressions in displays, calls and class bases
# >> code
def fun(a: list[i32], bases: tuple):
    print(*a, *a)
    b = [*a, *a]
    c = *a, *a
    d = {*a}
    for x in *a, *b:
        pass
    class A(*bases):
        pass
    return b
# <<


# > sema: a starred target must be in a list or tuple
# >> code
def fun(a: list[i32]):
    *b = a
# <<

# >> error:: SyntaxError: starred assignment target must be in a list or tuple


# > sema: one starred target per unpacking
# >> code
def fun(a: list[i32]):
    *b, *c = a
# <<

# >> error:: SyntaxError: multiple starred expressions in assignment
