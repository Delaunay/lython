# arithmetic & numbers
print(1 + 2, 3 - 5, 4 * 5, 7 / 2, 7 // 2, 7 % 3, 2 ** 8, 2 ** -1)
print((-7) // 2, (-7) % 3, 7 % -3, 7.5 // 2, 7.5 % 2)
print(1 << 10, 1024 >> 3, 6 & 3, 6 | 3, 6 ^ 3, ~5)
print(True + True, True & False, True | False, 3 * True)
print(0.1 + 0.2, float("1e20"), float("1e-7"), float("1.5e16"), 123456789.0, 1/3, 2.0, -0.0, float("inf"))
print(int("42"), int("-0x1f", 16), int("ff", 16), int(3.9), float("1.5"), int("1_000"))
print(abs(-3), abs(-2.5), round(2.5), round(3.5), round(3.14159, 2), divmod(17, 5), divmod(-17, 5))
print(min(3, 1, 2), max([4, 9, 2]), sum([1, 2, 3]), sum([0.5, 0.25]), pow(3, 4, 5))
print(hex(255), oct(8), bin(5), chr(65), ord("a"))
x = 10
x += 5
x -= 3
x *= 2
x //= 5
x **= 3
print(x)
print(1 < 2, 2 <= 1, 3 == 3.0, 1 != 1, "a" < "b", [1, 2] < [1, 3], (1, 2) == (1, 2))
one = 1
print(one is one, None is None, [] is [], one is not None)
print(not 0, not 1, not [], bool("x"), bool(0.0))
a = 5
print(1 < a < 10, 1 < a > 10, a if a > 3 else -a, a and 0, 0 or a, None or "default")
print(isinstance(1, int), isinstance(True, int), isinstance(1.0, (int, float)), isinstance("s", int))
print(type(1), type(1.5), type("s"), type([]), type(None))
print(type(3) is int, type(True).__name__)
