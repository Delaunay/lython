# version=2
# > name
# >> code
a += b# <<

# >> SSA
a += b# <<

# > name with expression
# >> code
a -= b * c# <<

# >> SSA
LY_0 = b * c
a -= LY_0# <<

# > attribute
# >> code
o.x += f(1)# <<

# >> SSA
LY_0 = getattr(o, "x")
LY_1 = f(1)
LY_0 += LY_1
setattr(o, "x", LY_0)# <<

# > subscript
# >> code
l[i] *= 2# <<

# >> SSA
LY_0 = getitem(l, i)
LY_0 *= 2
setitem(l, i, LY_0)# <<

