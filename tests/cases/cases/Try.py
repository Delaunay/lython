# version=2
# > 
# >> code
try:
    pass
except Exception as b:
    pass
else:
    pass
finally:
    pass
# <<

# >> error:: NameError: name 'Exception' is not defined



# > 
# >> code
def fun():
    try:
        pass
    except Exception as b:
        pass
    else:
        pass
    finally:
        pass
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'Exception' is not defined


# > 
# >> code
def fun():
    try:
        pass
    finally:
        pass
# <<



# > 
# >> code
class Fail:
    pass
class Other:
    pass
def fun(x: i32) -> i32:
    try:
        x = 1
    except Fail as e:
        f: Fail = e
    except (Fail, Other):
        x = 2
    except x:
        x = 3
    finally:
        y: str = 1
    return x
# <<

# >> error:: TypeError: expression `x` of type `i32` is not compatible with type `Type`
# >> error:: TypeError: expression `y` of type `str` is not compatible with expression `1` of type `i32`



# > sema: except* handlers name exception classes, `as e` is a group of them
# >> code
class Fail:
    pass
class Other:
    pass
def fun(x: i32) -> i32:
    try:
        x = 1
    except* Fail as e:
        x = 2
    except* (Fail, Other):
        for i in [1]:
            break
    except* x:
        x = 3
    return x
# <<

# >> error:: TypeError: expression `x` of type `i32` is not compatible with type `Type`



# > sema: break, continue and return cannot leave an except* handler
# >> code
class Fail:
    pass
def fun(x: i32) -> i32:
    while True:
        try:
            x = 1
        except* Fail:
            break
        try:
            x = 1
        except* Fail:
            continue
    try:
        x = 1
    except* Fail:
        return x
    return x
# <<

# >> error:: SyntaxError: 'break', 'continue' and 'return' cannot appear in an except* block
# >> error:: SyntaxError: 'break', 'continue' and 'return' cannot appear in an except* block
# >> error:: SyntaxError: 'break', 'continue' and 'return' cannot appear in an except* block
