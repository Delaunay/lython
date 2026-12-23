# version=2
# > call with nested expressions
# >> code
fun(1 + 2, sum([1, 2, 3]))# <<

# >> ANF
LY_0 = 1 + 2
LY_1 = [1, 2, 3]
LY_2 = sum(LY_1)
fun(LY_0, LY_2)# <<

# > call is already SSA
# >> code
fun(1, 2, 3, a, b, c)# <<

# >> ANF
fun(1, 2, 3, a, b, c)# <<

# > arguments evaluated left to right
# >> code
fun(a, (a := 2), a)# <<

# >> ANF
LY_0 = a
a = 2
fun(LY_0, a, a)# <<

# > starred and keywords
# >> code
fun(*args, k=v + 1, **kwargs)# <<

# >> ANF
LY_0 = v + 1
fun(*args, k=LY_0, **kwargs)# <<


# > a call can rebind a global read by a previous operand
# >> code
def g():
    global x
    x = 2
    return 3
fun(x, g(), y)# <<

# >> ANF
def g():
    global x
    x = 2
    return 3


LY_1 = x
LY_0 = g()
fun(LY_1, LY_0, y)# <<
