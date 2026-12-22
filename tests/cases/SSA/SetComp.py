# version=2
# > set comprehension
# >> code
x = {i % 3 for i in items}# <<

# >> SSA
def LY_0(LY_1):
    LY_2 = set()
    for i in LY_1:
        LY_3 = getattr(LY_2, "add")
        LY_4 = i % 3
        LY_3(LY_4)
    return LY_2


LY_5 = iter(items)
x = LY_0(LY_5)# <<

