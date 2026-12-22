# version=2
# > single comparison
# >> code
x = a < b# <<

# >> SSA
x = a < b# <<

# > chained comparison
# >> code
e = a < b < c < d# <<

# >> SSA
LY_0 = a < b
if LY_0:
    LY_0 = b < c
    if LY_0:
        LY_0 = c < d
e = LY_0# <<

# > chained comparison operands are evaluated once
# >> code
e = f(a) < g(b) < h(c)# <<

# >> SSA
LY_1 = f(a)
LY_2 = g(b)
LY_0 = LY_1 < LY_2
if LY_0:
    LY_3 = h(c)
    LY_0 = LY_2 < LY_3
e = LY_0# <<

