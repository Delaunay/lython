# version=2
# > yield from forwards send and gives the return value
# >> code
def f():
    r = yield from g()
    return r# <<

# >> ANF
def f():
    LY_0 = g()
    LY_1 = iter(LY_0)
    LY_2 = None
    while True:
        LY_3 = __builtin_yield_from(LY_1, LY_2)
        LY_4 = getitem(LY_3, 0)
        if LY_4:
            break
        LY_5 = getitem(LY_3, 1)
        LY_2 = yield LY_5
    r = getitem(LY_3, 1)
    return r

# <<
