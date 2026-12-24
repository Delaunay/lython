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
        LY_0 = getattr(self, "x")
        LY_1 = getattr(self, "x")
        return LY_0 * LY_1

# <<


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

    n

# <<
