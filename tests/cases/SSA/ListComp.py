# version=2
# > list comprehension
# >> code
x = [i * 2 for i in range(n) if i % 2]# <<

# >> SSA
def LY_0(LY_1):
    LY_2 = []
    for i in LY_1:
        LY_3 = i % 2
        if LY_3:
            LY_4 = getattr(LY_2, "append")
            LY_5 = i * 2
            LY_4(LY_5)
    return LY_2


LY_6 = range(n)
LY_7 = iter(LY_6)
x = LY_0(LY_7)# <<

