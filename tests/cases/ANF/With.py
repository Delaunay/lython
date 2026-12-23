# version=2
# > multiple items
# >> code
with open(p) as f, lock(f.x) as (a, b):
    pass
# <<

# >> ANF
LY_0 = open(p)
with LY_0 as f:
    LY_1 = getattr(f, "x")
    LY_2 = lock(LY_1)
    with LY_2 as LY_3:
        LY_4 = __builtin_unpack(LY_3, 2)
        a = getitem(LY_4, 0)
        b = getitem(LY_4, 1)
        pass# <<

