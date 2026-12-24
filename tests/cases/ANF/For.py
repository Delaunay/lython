# version=2
# > unpacking target
# >> code
for k, v in d.items():
    print(k, v)
# <<

# >> ANF
LY_0 = __builtin_getattr(d, "items")
LY_1 = LY_0()
for LY_2 in LY_1:
    LY_3 = __builtin_unpack(LY_2, 2)
    k = __builtin_getitem(LY_3, 0)
    v = __builtin_getitem(LY_3, 1)
    print(k, v)# <<

