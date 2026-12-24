# version=2
# > name
# >> code
a += b# <<

# >> ANF
a += b# <<

# > name with expression
# >> code
a -= b * c# <<

# >> ANF
LY_0 = b * c
a -= LY_0# <<

# > attribute
# >> code
o.x += f(1)# <<

# >> ANF
LY_0 = __builtin_getattr(o, "x")
LY_1 = f(1)
LY_0 += LY_1
__builtin_setattr(o, "x", LY_0)# <<

# > subscript
# >> code
l[i] *= 2# <<

# >> ANF
LY_0 = __builtin_getitem(l, i)
LY_0 *= 2
__builtin_setitem(l, i, LY_0)# <<

