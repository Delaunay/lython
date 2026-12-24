# version=2
# > attribute load
# >> code
a.x# <<

# >> ANF
__builtin_getattr(a, "x")# <<

# > attribute store
# >> code
a.x = b# <<

# >> ANF
__builtin_setattr(a, "x", b)# <<

# > method call
# >> code
a.b.c(1, 2)# <<

# >> ANF
LY_0 = __builtin_getattr(a, "b")
LY_1 = __builtin_getattr(LY_0, "c")
LY_1(1, 2)# <<

