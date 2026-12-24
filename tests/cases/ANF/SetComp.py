# version=2
# > set comprehension
# >> code
x = {i % 3 for i in items}# <<

# >> ANF
def LY_0(LY_1):
    LY_2 = __builtin_set()
    for i in LY_1:
        LY_3 = __builtin_getattr(LY_2, "add")
        LY_4 = i % 3
        LY_3(LY_4)
    return LY_2


LY_5 = __builtin_iter(items)
x = LY_0(LY_5)# <<

