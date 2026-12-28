# version=2
# > 
# >> code
a += b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# > 
# >> code
a -= b# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined




# > case: VM_Aug_Add_i32
# >> code
def fun(a: i32) -> i32:
    a += 1
    return a
# <<

# >> call
fun(0)# <<

# >> result
1# <<


# > 
# >> code
def fun(a: i32, b: i32) -> i32:
    a += b
    return a
# <<

# >> call
fun(2, 1)# <<

# > 
# >> code
def fun(a: i32, b: i32) -> i32:
    a -= b
    return a
# <<

# >> call
fun(2, 1)# <<



# > 
# >> code
def use(f: f64, i: i32, s: str, xs: list[i32]) -> f64:
    f += 1
    f /= 2
    s += "x"
    s *= 2
    xs += xs
    i /= 2
    i += 1.5
    s += 1
    return f
# <<

# >> error:: TypeError: unsupported operand type(s) for Add: 'str' and 'i32'


# > an annotated variable does not keep its type through `+=` either: `i += 1.5` makes it unknown
# > (python ints grow), so the next `i` is not an i32
# >> code
def fun(a: i32, b: i32) -> f64:
    i: i32 = a
    i += b
    return i + 1
# <<

# >> call:: fun(1, 2)
# >> type:: f64


# > sema: augmented assignment of a call
# >> code
def fun(f):
    f() += 1
# <<

# >> error:: SyntaxError: 'function call' is an illegal expression for augmented assignment


# > sema: augmented assignment of a tuple
# >> code
def fun(a, b):
    a, b += 1
# <<

# >> error:: SyntaxError: 'tuple' is an illegal expression for augmented assignment
