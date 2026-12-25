# version=2
# > methods are lowered
# >> code
class Point(Base):
    x: int

    def norm(self):
        return self.x * self.x
# <<

# >> ANF
class Point(Base):
    x: int

    def norm(self):
        LY_0 = __builtin_getattr(self, "x")
        LY_1 = __builtin_getattr(self, "x")
        return LY_0 * LY_1# <<


# > any statement is allowed in a class body
# >> code
class Stmts:
    print(1)
    for i in range(3):
        print(i)
    n = 1
    n
# <<

# >> ANF
class Stmts:
    print(1)
    LY_0 = range(3)
    for i in LY_0:
        print(i)
    n = 1
    n# <<

# > type parameters: an annotation scope, Generic[T] is the last base
# >> code
@deco
class Box[T, *Ts](Base, metaclass=M):
    """doc"""
    x: T = 1
    def get[U](self, u: U) -> T:
        return self.x
# <<

# >> ANF
def LY_0():
    T = __builtin_typeparam("T")
    Ts = __builtin_typeparam("*Ts")
    LY_2 = __builtin_generic(T, Ts)

    # Box is stored in LY_1
    class Box(Base, LY_2, metaclass=M):
        """doc"""
        __type_params__ = T, Ts
        x: T = 1

        def LY_3():
            U = __builtin_typeparam("U")

            # get is stored in LY_4
            def get(self, u: U) -> T:
                return __builtin_getattr(self, "x")

            LY_5 = U,
            __builtin_setattr(LY_4, "__type_params__", LY_5)
            return LY_4

        LY_6 = LY_3()
        get = LY_6

    return LY_1


LY_7 = LY_0()
Box = deco(LY_7)# <<
