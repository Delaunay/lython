# repr(float) is the shortest string that round trips (and the closest to the
# value among the shortest ones), exponent notation when exp < -4 or exp >= 16
from typing import Any

# powers of two, both directions
for e in range(-1074, 1024, 7):
    print(repr(2.0 ** e))
for e in [-24, 89, 52, 53, 54, 63, 64, -1022, -1023, -1074, 1023]:
    print(e, repr(2.0 ** e), repr(-(2.0 ** e)))

# powers of ten and the notation boundaries
for e in range(-20, 25):
    print(repr(10.0 ** e), repr(1.5 * 10.0 ** e))
for x in [1e16, 1e15, 9999999999999998.0, 1e-4, 1e-5, 0.0001, 0.00001, 123456789012345678.0,
          1e22, 1e23, 5e-324, 2.2250738585072014e-308, 1.7976931348623157e308,
          0.1, 0.2, 0.1 + 0.2, 0.3, 1 / 3, 2 / 3, 100.0, 1e100, 1.0, -1.0]:
    print(repr(x))

# special values
print(repr(0.0), repr(-0.0), repr(float('inf')), repr(float('-inf')), repr(float('nan')))

# random looking doubles (a deterministic linear congruential generator)
seed: Any = 12345
for i in range(200):
    seed = (seed * 6364136223846793005 + 1442695040888963407) % (2 ** 64)
    mantissa = (seed >> 11) / 2.0 ** 53
    exponent = (seed % 80) - 40
    x = mantissa * 10.0 ** exponent
    if seed % 3 == 0:
        x = -x
    print(repr(x))

# subnormals
x = 5e-324
for i in range(30):
    print(repr(x))
    x = x * 3.0

# every path shares the same function
x = 2.0 ** -24
y = 2.0 ** 89
print(x, y)
print(str(x), str(y))
print(f"{x} {y} {x!r} {y!s}")
print(format(x, ''), format(y, ''))
print("%r %s" % (x, y))
print([x, y], (x, y), {x: y}, {x})
print(complex(x, y))
print(f"{x:}", f"{y:>30}")
