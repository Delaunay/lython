# version=2
# > annotation is kept as is
# >> code
x: List[int] = f(a.b)# <<

# >> ANF
LY_0 = __builtin_getattr(a, "b")
x: List[int] = f(LY_0)# <<

