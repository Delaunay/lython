# version=2
# > list comprehension
# >> code
x = [i * 2 for i in range(n) if i % 2]# <<

# >> ANF
def LY_0(LY_1):
    LY_2 = []
    for i in LY_1:
        LY_3 = i % 2
        if LY_3:
            LY_4 = __builtin_getattr(LY_2, "append")
            LY_5 = i * 2
            LY_4(LY_5)
    return LY_2


LY_6 = range(n)
LY_7 = __builtin_iter(LY_6)
x = LY_0(LY_7)# <<


# > async comprehensions are lowered to async functions
# >> code
async def f(ys):
    a = [x async for x in ys if x]
    b = [await g(x) for x in ys]
    c = (x async for x in ys)
    return a# <<

# >> ANF
async def f(ys):
    async def LY_0(LY_1):
        LY_2 = []
        async for x in LY_1:
            if x:
                LY_3 = __builtin_getattr(LY_2, "append")
                LY_3(x)
        return LY_2

    LY_4 = __builtin_aiter(ys)
    LY_5 = LY_0(LY_4)
    a = await LY_5

    async def LY_6(LY_7):
        LY_8 = []
        for x in LY_7:
            LY_9 = __builtin_getattr(LY_8, "append")
            LY_10 = g(x)
            LY_11 = await LY_10
            LY_9(LY_11)
        return LY_8

    LY_12 = __builtin_iter(ys)
    LY_13 = LY_6(LY_12)
    b = await LY_13

    async def LY_14(LY_15):
        async for x in LY_15:
            yield x

    LY_16 = __builtin_aiter(ys)
    c = LY_14(LY_16)
    return a# <<
