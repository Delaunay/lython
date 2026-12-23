# version=2
# > Simple Addition
# >> code
a + b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a - b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a * b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a << b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a ^ b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > case: VM_BinOp_Add_i32
# >> code
def fun(a: i32) -> i32:
    return a + 1
# <<

# >> call
fun(1)# <<<

# >> expected
2# <<


# > case: VM_BoolAnd_True
# >> code
def fun() -> bool:
    return 1 < 2 and 2 < 3
# <<

# >> call
fun()# <<

# >> expected
True# <<

# > case: VM_BoolAnd_False
# >> code
def fun() -> bool:
    return 1 > 2 and 2 > 3
# <<

# >> call
fun()# <<

# >> expected
False# <<



# version=2
# > 
# >> code
def fun(a: bool, b: bool) -> bool:
    return a and b
# <<

# >> call
fun(True, False)# <<

# > 
# >> code
def fun(a: bool, b: bool) -> bool:
    return a or b
# <<

# >> call
fun(True, False)# <<

# > 
# >> code
def fun(a: bool, b: bool, c: bool) -> bool:
    return a or b or c
# <<

# >> call
fun(True, False, False)# <<

# > 
# >> code
def fun(a: f64, b: f64) -> f64:
    return a + b
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: f64, b: f64) -> f64:
    return a - b
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: f64, b: f64) -> f64:
    return a * b
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: i32, b: i32) -> i32:
    return a << b
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(a: i32, b: i32) -> i32:
    return a ^ b
# <<

# >> call
fun()# <<



# > 
# >> code
class Vec:
    def __init__(self, x: f64):
        self.x = x
    def __add__(self, other: Vec) -> Vec:
        return Vec(self.x + other.x)
    def __mul__(self, k: f64) -> Vec:
        return Vec(self.x * k)
    def __rmul__(self, k: i32) -> str:
        return "r"
    def __iadd__(self, k: f64) -> Vec:
        return self
    def __neg__(self) -> Vec:
        return Vec(-self.x)
class Plain:
    pass
def use(a: Vec, b: Vec, p: Plain) -> Vec:
    c: Vec = a + b
    d: Vec = a * 2.0
    e: str = 3 * a
    f: Vec = -a
    g = a + 1
    h = p + p
    i = -p
    j: bool = not p
    k = a - b
    a += 1.0
    a += b
    a += "s"
    return c
# <<

# >> error:: TypeError: unsupported operand type(s) for Add: 'Vec' and 'i32'
# >> error:: TypeError: unsupported operand type(s) for Add: 'Plain' and 'Plain'
# >> error:: TypeError: unsupported operand type(s) for USub: 'Plain' and 'None'
# >> error:: TypeError: unsupported operand type(s) for Sub: 'Vec' and 'Vec'
# >> error:: TypeError: unsupported operand type(s) for Add: 'Vec' and 'str'
