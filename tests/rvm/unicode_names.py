# non ASCII identifiers
é = 1
naïve_ñ = é + 2
π = 3.14
名前 = "x"
print(é, naïve_ñ, π, 名前)


def café(ü):
    return ü * 2


class Größe:
    def __init__(self, wert):
        self.wert = wert


print(café(2), Größe(5).wert)
