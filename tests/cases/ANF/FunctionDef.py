# version=2
# > decorators and defaults
# >> code
@cache(1 + 2)
def fun(a: List[int], b=f(1)) -> Dict[str, int]:
    return a[0] + b
# <<

# >> ANF
LY_0 = 1 + 2
LY_1 = cache(LY_0)
LY_2 = f(1)
@LY_1
def fun(a: List[int], b=LY_2) -> Dict[str, int]:
    LY_3 = getitem(a, 0)
    return LY_3 + b

# <<

