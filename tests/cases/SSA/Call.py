# version=2
# > call with nested expressions
# >> code
fun(1 + 2, sum([1, 2, 3]))# <<

# >> SSA
LY_0 = 1 + 2
LY_1 = [1, 2, 3]
LY_2 = sum(LY_1)
fun(LY_0, LY_2)# <<

# > call is already SSA
# >> code
fun(1, 2, 3, a, b, c)# <<

# >> SSA
fun(1, 2, 3, a, b, c)# <<

# > arguments evaluated left to right
# >> code
fun(a, (a := 2), a)# <<

# >> SSA
LY_0 = a
a = 2
fun(LY_0, a, a)# <<

# > starred and keywords
# >> code
fun(*args, k=v + 1, **kwargs)# <<

# >> SSA
LY_0 = v + 1
fun(*args, k=LY_0, **kwargs)# <<

