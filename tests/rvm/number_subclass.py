# user subclasses of float, complex and bytes
import math


class F(float):
    def half(self):
        return self / 2


f = F(3.0)
print(f, repr(f), type(f).__name__, isinstance(f, float), f.half(), type(f.half()).__name__)
print(f + 1, 1 + f, f * f, -f, +f, abs(F(-2.5)), f ** 2, f // 2, f % 2, divmod(f, 2), round(f), int(f))
print(type(f + 1).__name__, type(-f).__name__, type(+f).__name__, f == 3, 3 == f, f < 4, hash(f) == hash(3))
print(f.is_integer(), float(f), type(float(f)).__name__, str(f), f"{f:.2f}", "%.1f" % f, "%d" % f)
print({3: "x"}[f], f in [3], bool(F(0.0)), bool(f), max(f, 2), sorted([F(2.5), 1, f]), F(), F("1.5"), F(2))
print(float.__add__(f, 1), float.__eq__(f, 3), float.__lt__(f, "x"), F.__name__, math_ok := float.is_integer(f))
f.unit = "m"
print(f.unit, f.__dict__, isinstance(F(1), F), F(1) is not F(1), str(F(1e300)), repr(F("inf")))


class Celsius(float):
    def __new__(cls, value):
        return super().__new__(cls, value - 273.15)

    def __repr__(self):
        return "Celsius(" + float.__repr__(self) + ")"

    def __add__(self, other):
        return Celsius(float(self) + other + 273.15)

    def __eq__(self, other):
        return abs(float(self) - float(other)) < 0.01

    __hash__ = float.__hash__


c = Celsius(300)
print(c, [c], str(c), c + 1, c == 26.86, c != 26.86, {c: 1}[c], 1 + c, type(1 + c).__name__)


class Z(complex):
    def norm(self):
        return abs(self)


z = Z(3, 4)
print(z, repr(z), type(z).__name__, z.norm(), z.real, z.imag, z.conjugate(), z + 1, type(z + 1).__name__)
print(z == complex(3, 4), z * 2, -z, hash(Z(2)) == hash(2), Z(), Z("1+2j"), isinstance(z, complex), bool(Z()))


class B(bytes):
    def shout(self):
        return self.upper()


bb = B(b"abc")
print(bb, repr(bb), type(bb).__name__, bb.shout(), type(bb.shout()).__name__, bb + b"d", type(bb + b"d").__name__)
print(bb == b"abc", b"abc" == bb, hash(bb) == hash(b"abc"), {b"abc": 1}[bb], bb[0], bb[0:2], len(bb), 98 in bb)
print(B(3), B([65, 66]), B("é", "utf-8"), bb.decode(), list(bb), isinstance(bb, bytes), bb < b"abd", str(bb))


class Hexed(bytes):
    def __new__(cls, text):
        return super().__new__(cls, bytes.fromhex(text))

    def __str__(self):
        return "Hexed:" + self.hex()


h = Hexed("4142")
print(h, repr(h), h == b"AB", f"{h}", "%s" % h)


# conversions and math of the number subclasses, __iadd__ of a list subclass


class F(float):
    pass


class I(int):
    pass


class L(list):
    def __iadd__(self, other):
        self.append("iadd")
        return self


x = F(2.5)
print(math.floor(x), math.ceil(x), math.sqrt(F(4)), math.isnan(x), math.trunc(x), round(x, 1), sum([x, F(1)]))
print(pow(x, 2), pow(I(2), I(10), I(7)), divmod(I(7), 2), I(7) / 2, f"{I(255):x}", "%x" % I(255), "%5.1f" % x)
print(complex(x, I(1)), float(I(3)), int(F(3.9)), bool(I(0)), range(I(3)), [1, 2, 3][I(1)], "abc"[I(1)])
l = L([1])
l += [2]
print(l, type(l).__name__)
s = I(5)
s += 1
print(s, type(s).__name__, F(1.0) == I(1), hash(F(1.0)) == hash(I(1)), {F(1.0): "f"}[1], str(I(7)), repr(F(0.1)))
print(x.__class__.__name__, I(5).bit_length(), (I(5)).__index__())
