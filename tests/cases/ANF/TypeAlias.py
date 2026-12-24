# version=2
# > the value is a function called by __value__
# >> code
type Number = int# <<

# >> ANF
def LY_0():
    return int


Number = __builtin_typealias("Number", LY_0)# <<

# > the type parameters are the parameters of the function
# >> code
type Pair[T, *Ts, **P] = tuple[T, T]# <<

# >> ANF
def LY_0(T, Ts, P):
    LY_1 = T, T
    return getitem(tuple, LY_1)


Pair = __builtin_typealias("Pair", LY_0, "T", "*Ts", "**P")# <<
