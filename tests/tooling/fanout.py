# a call graph that fans out: `f0` calls `f1` .. `f9`, every one of them calls `leaf` a hundred
# times. The traversal reads every neighbour once and every call site once, however many paths
# reach it, and the budget is the one the caller asked for
def f0():
    f1()
    f2()
    f3()
    f4()
    f5()
    f6()
    f7()
    f8()
    f9()


def f1():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f2():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f3():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f4():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f5():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f6():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f7():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f8():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def f9():
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()
    leaf()


def leaf():
    return 1