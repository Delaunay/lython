# Numbers: arbitrary precision ints and complex numbers


def show_error(fn):
    try:
        print("no error", fn())
    except Exception as err:
        print(type(err).__name__, err)


def big_ints():
    x = 2 ** 100
    print(x, type(x), type(x) is int, isinstance(x, int))
    print(x + 1, x - 1, -x, +x, x * x, x // 7, x % 7, -x // 7, -x % 7)
    print(x // -7, x % -7, divmod(x, 12345), divmod(-x, 12345))
    print(123456789012345678901234567890, -123456789012345678901234567890)
    print(0xFFFFFFFFFFFFFFFFFFFF, 0o7777777777777777777777777, 0b1 << 70)

    # int64 overflow promotes
    big = 9223372036854775807
    print(big + 1, big * 2, big ** 2, -big - 2, (-big - 1) // -1, abs(-big - 1), -(-big - 1))
    print(1 << 63, 1 << 64, 3 ** 50, 10 ** 30 - 10 ** 30, 2 ** 64 // 2 ** 32)
    total = 0
    for i in range(4):
        total += big
    print(total, sum([big, big, big]))

    # comparisons
    print(x > big, x < big, x == 2 ** 100, x != x + 1, x > 1.5, x < 1e40, 2 ** 70 == 2.0 ** 70)
    print(2 ** 53 + 1 == 2.0 ** 53, 2 ** 53 + 1 > 2.0 ** 53, max(x, 3, -x), min(x, 3, -x))
    print(sorted([x, -x, 0, big, -big]))
    print({2 ** 70: "a"}[2.0 ** 70], hash(2 ** 70) == hash(2.0 ** 70), len({x, x + 0, 2 ** 100}))

    # bitwise, shifts
    print(x | 1, x & (x - 1), x ^ -1, ~x, x >> 90, -x >> 90, x >> 200, -x >> 200, x << 3)

    # mixed with floats
    print(x / 2, x * 0.5, x + 0.5, float(x), 10 ** 30 / 10 ** 28, x / x, 7 / 2 ** 70)
    print(2 ** -2, (-2) ** 63, (-2) ** 64)

    # conversions
    print(int("123456789012345678901234567890"), int("-ffffffffffffffffffff", 16), int(1e30))
    print(str(x), repr(x), hex(x), oct(-x), bin(2 ** 65), f"{x:,}", f"{x:x}", "%d" % x, "{:>35}".format(x))
    print(bool(x), x.bit_length(), round(x), int(x) == x, pow(2, 100, 1000007), pow(x, 3, 10 ** 25))

    show_error(lambda: float(10 ** 400))
    show_error(lambda: 10 ** 400 / 3)
    show_error(lambda: x // 0)
    show_error(lambda: x % 0)
    show_error(lambda: [1, 2][x])
    show_error(lambda: x << -1)


def complexes():
    z = 1 + 2j
    print(2j, z, 1 - 2j, -2j, -(0j), complex(1, -0.0), complex(-0.0, -1), 1.5j, 1e20j)
    print(type(z), isinstance(z, complex), z.real, z.imag, z.conjugate(), abs(3 + 4j))
    print(z + 1, 1 + z, z - 1.5, z * z, z * 2, 2 * z, z / 2, 1 / z, z / (3 - 4j))
    print(z ** 2, z ** -2, z ** 0, z ** 0.5, 2 ** z, z ** z)
    print(z == 1 + 2j, z != z, 1 + 0j == 1, 2.0 == 2 + 0j, hash(1 + 0j) == hash(1), bool(0j), bool(z))
    print(complex(), complex(3), complex(1.5, 2), complex(z), complex(1, 2j), complex("1+2j"))
    print(complex(" (1-2.5e3J) "), complex("-j"), complex("3"), complex("2.5j"), repr(complex("nan+infj")))
    print(str(z), f"{z}", "%s" % z, [z, 2j], {z: 1}[1 + 2j])
    show_error(lambda: z // 2)
    show_error(lambda: z % 2)
    show_error(lambda: z < 1)
    show_error(lambda: 1 / 0j)
    show_error(lambda: 0j ** -1)
    show_error(lambda: complex("abc"))
    show_error(lambda: float(z))


big_ints()
complexes()
