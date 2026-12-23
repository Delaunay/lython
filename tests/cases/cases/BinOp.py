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

# >> result
2# <<


# > case: VM_BoolAnd_True
# >> code
def fun() -> bool:
    return 1 < 2 and 2 < 3
# <<

# >> call
fun()# <<

# >> result
True# <<

# > case: VM_BoolAnd_False
# >> code
def fun() -> bool:
    return 1 > 2 and 2 > 3
# <<

# >> call
fun()# <<

# >> result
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


# > 
# >> code
def use(i: i32, j: i64, f: f64, b: bool, s: str, xs: list[i32], st: set[i32], d: dict[str, i32]) -> f64:
    a: f64 = i / 2
    c: f64 = i + f
    e: i64 = i + j
    g: i32 = i // 2
    h: i32 = b + b
    k: bool = b & b
    m: str = s * 3 + "x"
    n: list[i32] = xs + xs + xs * 2
    o: set[i32] = st | st
    p: str = "%d" % i
    q: dict[str, i32] = d | d
    bad1 = f << 1
    bad2 = s + i
    bad3 = xs + st
    bad4: i32 = i / 2
    return a
# <<

# >> error:: TypeError: unsupported operand type(s) for LShift: 'f64' and 'i32'
# >> error:: TypeError: unsupported operand type(s) for Add: 'str' and 'i32'
# >> error:: TypeError: unsupported operand type(s) for Add: 'Array[i32]' and 'Set[i32]'
# >> error:: TypeError: expression `bad4` of type `i32` is not compatible with expression `i / 2` of type `f64`
