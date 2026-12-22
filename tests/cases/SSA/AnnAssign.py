# version=2
# > annotation is kept as is
# >> code
x: List[int] = f(a.b)# <<

# >> SSA
LY_0 = getattr(a, "b")
x: List[int] = f(LY_0)# <<

