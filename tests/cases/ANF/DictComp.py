# version=2
# > dict comprehension
# >> code
x = {k: v + 1 for k, v in d.items()}# <<

# >> ANF
def LY_0(LY_1):
    LY_2 = {}
    for LY_3 in LY_1:
        LY_4 = __builtin_unpack(LY_3, 2)
        k = __builtin_getitem(LY_4, 0)
        v = __builtin_getitem(LY_4, 1)
        LY_5 = v + 1
        __builtin_setitem(LY_2, k, LY_5)
    return LY_2


LY_6 = __builtin_getattr(d, "items")
LY_7 = LY_6()
LY_8 = __builtin_iter(LY_7)
x = LY_0(LY_8)# <<

