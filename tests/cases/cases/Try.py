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

# > builtins.pyi: the exception classes
# >> code
class ParseError(ValueError):
    def __init__(self, line: i32):
        super().__init__(f"line {line}")
        self.line = line

def parse(s: str) -> int:
    try:
        return int(s)
    except ValueError as e:
        print(e.args)
        raise ParseError(1) from e

x = ParseError(1, 2)
y = KeyError("k")
w: LookupError = y
# <<

# >> error:: TypeError: ParseError.__init__() takes 2 positional arguments but 3 were given


# > 
# >> code
def handled() -> str:
    try:
        value = int("x")
    except ValueError as err:
        message = str(err)
    else:
        message = ""
    return message
# <<
