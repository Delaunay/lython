# int / int is correctly rounded, for big ints and ints above 2**53
cases = [
    (10 ** 30, 3), (2 ** 64 + 1, 2 ** 11), (-(10 ** 25 + 7), 13), (10 ** 400, 10 ** 399),
    (2 ** 1000 + 1, 2 ** 999), (1, 10 ** 30), (12345678901234567890123, 98765432109876543),
    (2 ** 53 + 1, 1), (3 ** 200, 7 ** 90), (10 ** 300 * 17, 10 ** 300 * 3),
]
for a, b in cases:
    print(repr(a / b))
try:
    (10 ** 400) / 1
except OverflowError as e:
    print("OverflowError", e)
print(1 / (10 ** 400))
for a, b in [(2 ** 62 + 1, 3), (9007199254740993, 7), (-(2 ** 60 + 12345), 2 ** 55 + 3), (2 ** 63 - 1, 10 ** 17 + 3)]:
    print(repr(a / b))
