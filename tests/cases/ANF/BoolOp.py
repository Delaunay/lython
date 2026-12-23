# version=2
# > and short circuit
# >> code
x = a and f(b)# <<

# >> ANF
LY_0 = a
if LY_0:
    LY_0 = f(b)
x = LY_0# <<

# > or short circuit
# >> code
x = a or f(b) or c# <<

# >> ANF
LY_0 = a
if not LY_0:
    LY_0 = f(b)
    if not LY_0:
        LY_0 = c
x = LY_0# <<

# > mixed
# >> code
x = a and b or c# <<

# >> ANF
LY_0 = a
if LY_0:
    LY_0 = b
if not LY_0:
    LY_0 = c
x = LY_0# <<

