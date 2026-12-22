# version=2
# > nested binary operators
# >> code
x = a + b * c - d# <<

# >> SSA
LY_0 = b * c
LY_1 = a + LY_0
x = LY_1 - d# <<

