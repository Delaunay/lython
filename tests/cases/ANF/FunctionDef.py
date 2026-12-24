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
    LY_3 = __builtin_getitem(a, 0)
    return LY_3 + b# <<


# > type parameters: an annotation scope, the decorators and defaults are evaluated before it
# >> code
@cache(1 + 2)
def fun[T, U: int](a: T, b: U = f(1), *, c=g()) -> T:
    return fun(a)
# <<

# >> ANF
LY_0 = 1 + 2
LY_1 = cache(LY_0)
LY_2 = f(1)
LY_3 = g()


def LY_4(LY_6, LY_7):
    T = __builtin_typeparam("T")

    def LY_8():
        return int

    U = __builtin_typeparam("U", LY_8)

    def fun(a: T, b: U = LY_6, *, c=LY_7) -> T:
        return fun(a)

    LY_9 = T, U
    __builtin_setattr(LY_5, "__type_params__", LY_9)
    return LY_5


LY_10 = LY_4(LY_2, LY_3)
fun = LY_1(LY_10)# <<
