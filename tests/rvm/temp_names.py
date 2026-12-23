# user names that look like the temporaries of the lowering pass (LY_<n>)
LY_0 = "global LY_0"
LY_1 = [1, 2, 3]


# short circuits and comparisons create temporaries
def uses_globals(a, b):
    x = a and b or LY_0
    return x, LY_0, len(LY_1)


def local_names(LY_2):
    LY_3 = LY_2 * 2
    t = (LY_2 < LY_3 < 100) and [i for i in LY_1 if i > 1]
    return LY_3, t


print(uses_globals(0, 1))
print(uses_globals(1, 2))
print(local_names(5))
