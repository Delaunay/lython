# version=2
# > conditional expression
# >> code
x = f(a) if c else g(b)# <<

# >> ANF
if c:
    LY_0 = f(a)
else:
    LY_0 = g(b)
x = LY_0# <<

