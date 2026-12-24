# comparison dunders of the subclasses of int, list, tuple, dict, set
class Mod5(int):
    def __eq__(self, other):
        return int(self) % 5 == int(other) % 5

    def __hash__(self):
        return int(self) % 5

    def __lt__(self, other):
        return int(self) % 5 < int(other) % 5


m = Mod5(7)
print(m == 2, 2 == m, m != 2, m == 3, m < 4, 4 > m, m <= 2, {m: "a"}[Mod5(12)], 12 in {m}, m)
print(sorted([Mod5(9), Mod5(5), Mod5(13)]), max(Mod5(9), Mod5(5)), m + 1, type(m + 1).__name__)
print(int.__eq__(m, 7), int.__lt__(m, 8), int.__eq__(m, 7.0), int.__add__(m, 1), int.__add__(m, 1.5))
print(hash(Mod5(3)), hash(int(Mod5(3))), +m, type(+m).__name__, -m, abs(Mod5(-3)), ~m, m // 2, m << 1)


class Rev(list):
    def __lt__(self, other):
        return list.__gt__(self, other)

    def __eq__(self, other):
        return sorted(self) == sorted(other)


print(sorted([Rev([1]), Rev([3]), Rev([2])]), Rev([1, 2]) == [2, 1], [2, 1] == Rev([1, 2]), Rev([1]) != [1])
print(Rev([1]) < [2], [2] > Rev([1]), Rev([3]) > [1], list.__eq__(Rev([1, 2]), [2, 1]))


class Point(tuple):
    def __gt__(self, other):
        return sum(self) > sum(other)

    def __add__(self, other):
        return Point(a + b for a, b in zip(self, other))


p = Point((1, 5))
print(p > (3, 2), (3, 2) < p, p + (1, 1), type(p + (1, 1)).__name__, (0,) + p, hash(p) == hash((1, 5)))
print(p == (1, 5), p < (2, 0), tuple.__add__(p, (9,)), super(Point, p).__add__((9,)))


class AnyDict(dict):
    def __eq__(self, other):
        return True

    __hash__ = None


print(AnyDict(a=1) == {}, {} == AnyDict(), AnyDict() != {}, dict.__eq__(AnyDict(a=1), {}))


class Lenient(set):
    def __le__(self, other):
        return True


print(Lenient({9}) <= {1}, {1} >= Lenient({9}), Lenient({1}) < {1, 2}, set.__le__(Lenient({9}), {1}))


class NoHash(str):
    def __eq__(self, other):
        return True


try:
    hash(NoHash("x"))
except TypeError as e:
    print(e)
print(NoHash("x") == "y", "y" == NoHash("x"), NoHash("x") != "y")


class Base(str):
    def __eq__(self, other):
        return "Base"

    def __hash__(self):
        return 1


class Child(Base):
    def __eq__(self, other):
        return "Child"


try:
    hash(Child("q"))
except TypeError as e:
    print(e)
print(Base("a") == Child("a"), Child("a") == Base("a"), "a" == Child("a"), hash(Base("a")))


class FS(frozenset):
    def total(self):
        return sum(self)

    def __lt__(self, other):
        return len(self) < len(other)


fs = FS([1, 2, 3])
print(type(fs).__name__, sorted(fs), fs.total(), len(fs), 2 in fs, fs == {1, 2, 3}, hash(fs) == hash(frozenset([1, 2, 3])))
print({fs: 1}[frozenset([1, 2, 3])], fs < {9, 8, 7, 6}, {9, 8, 7, 6} > fs, frozenset.__lt__(fs, {1, 2, 3, 4}))
inner = frozenset([5])
print(FS(inner), type(inner).__name__, isinstance(fs, frozenset), sorted(fs | {4}), type(fs | {4}).__name__)


class S(set):
    pass


class I(int):
    def __lt__(self, other):
        return "I.__lt__"


print(repr(S()), S([1]), [S([2])], 1.5 < I(2), I(2) > 1.5, 2 < I(3), 1.0 == I(1))
