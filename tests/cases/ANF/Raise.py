# version=2
# > raise from
# >> code
raise ValueError(a + b) from e# <<

# >> ANF
LY_0 = a + b
LY_1 = ValueError(LY_0)
raise LY_1 from e# <<

