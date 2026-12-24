# version=2
# > simple
# >> code
a = b + c# <<

# >> ANF
a = b + c# <<

# > swap
# >> code
a, b = b, a# <<

# >> ANF
LY_0 = b
LY_1 = a
a = LY_0
b = LY_1# <<

# > parallel without conflict
# >> code
a, b = c, d# <<

# >> ANF
a = c
b = d# <<

# > unpacking
# >> code
a, (b, c) = value# <<

# >> ANF
LY_0 = __builtin_unpack(value, 2)
a = __builtin_getitem(LY_0, 0)
LY_1 = __builtin_getitem(LY_0, 1)
LY_2 = __builtin_unpack(LY_1, 2)
b = __builtin_getitem(LY_2, 0)
c = __builtin_getitem(LY_2, 1)# <<

# > star unpacking
# >> code
first, *rest, last = items# <<

# >> ANF
LY_0 = __builtin_unpack_ex(items, 1, 1)
first = __builtin_getitem(LY_0, 0)
rest = __builtin_getitem(LY_0, 1)
last = __builtin_getitem(LY_0, 2)# <<

# > chained
# >> code
a = b = f(c)# <<

# >> ANF
LY_0 = f(c)
a = LY_0
b = LY_0# <<

# > mixed targets
# >> code
o.x, l[0] = f(1)# <<

# >> ANF
LY_0 = f(1)
LY_1 = __builtin_unpack(LY_0, 2)
LY_2 = __builtin_getitem(LY_1, 0)
__builtin_setattr(o, "x", LY_2)
LY_3 = __builtin_getitem(LY_1, 1)
__builtin_setitem(l, 0, LY_3)# <<

