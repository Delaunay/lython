# version=2
# > attribute load
# >> code
a.x# <<

# >> ANF
getattr(a, "x")# <<

# > attribute store
# >> code
a.x = b# <<

# >> ANF
setattr(a, "x", b)# <<

# > method call
# >> code
a.b.c(1, 2)# <<

# >> ANF
LY_0 = getattr(a, "b")
LY_1 = getattr(LY_0, "c")
LY_1(1, 2)# <<

