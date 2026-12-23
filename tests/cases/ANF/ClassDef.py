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

