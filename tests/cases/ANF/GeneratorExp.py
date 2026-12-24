# version=2
# > generator expression
# >> code
x = sum(i * i for i in items)# <<

# >> ANF
def LY_0(LY_1):
    for i in LY_1:
        LY_2 = i * i
        yield LY_2


LY_3 = __builtin_iter(items)
LY_4 = LY_0(LY_3)
x = sum(LY_4)# <<

