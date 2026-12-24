# version=2
# > the value is a function called by __value__
# >> code
type Number = int# <<

# >> ANF
def LY_0():
    return int


Number = __builtin_typealias("Number", LY_0)# <<

# > the type parameters are made by an annotation scope
# >> code
type Pair[T, *Ts, **P] = tuple[T, T]# <<

# >> ANF
def LY_1():
    T = __builtin_typeparam("T")
    Ts = __builtin_typeparam("*Ts")
    P = __builtin_typeparam("**P")

    def LY_0():
        LY_2 = T, T
        return __builtin_getitem(tuple, LY_2)

    return __builtin_typealias("Pair", LY_0, T, Ts, P)


Pair = LY_1()# <<

# > the bounds and constraints are lambdas
# >> code
type Map[K: Hashable, V: (int, str)] = dict[K, V]# <<

# >> ANF
def LY_1():
    def LY_2():
        return Hashable

    K = __builtin_typeparam("K", LY_2)

    def LY_3():
        return int, str

    V = __builtin_typeparam("V", LY_3, True)

    def LY_0():
        LY_4 = K, V
        return __builtin_getitem(dict, LY_4)

    return __builtin_typealias("Map", LY_0, K, V)


Map = LY_1()# <<
