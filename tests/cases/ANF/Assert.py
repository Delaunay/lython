# version=2
# > assert with message
# >> code
assert x > 0, "negative " + str(x)# <<

# >> ANF
LY_0 = x > 0
if not LY_0:
    LY_1 = str(x)
    LY_2 = "negative " + LY_1
    raise __builtin_AssertionError(LY_2)# <<

