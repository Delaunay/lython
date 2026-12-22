# version=2
# > 
# >> code
{a: b, c: d}# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined
# >> error:: NameError: name 'd' is not defined


# > 
# >> code
def fun():
    return {1: 2, 3: 4}
# <<

# >> call
fun()# <<


# > 
# >> code
def fun(a: Dict[i32, i32], b: Dict[i32, i32]) -> Dict[i32, i32]:
    return {**a, **b}
# <<


# > 
# >> code
def fun(a: Dict[i32, i32]) -> Dict[i32, i32]:
    return {1: 2, **a, 3: 4}
# <<

