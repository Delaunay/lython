# The attributes and methods of int, bool and float


def show_error(fn):
    try:
        print("no error", fn())
    except Exception as err:
        print(type(err).__name__, err)


class I(int):
    pass


class F(float):
    pass


def ints():
    big = 10**30
    for x in (0, 5, -7, big, -big, True, False, I(9)):
        print(x.real, x.imag, x.numerator, x.denominator, x.conjugate(), type(x.real).__name__)
        print(x.bit_length(), x.bit_count(), x.as_integer_ratio(), x.is_integer())
    print((-(2**63)).bit_count(), (2**64 - 1).bit_count(), type(True.conjugate()))
    print((5).real, 5 .imag, (5).conjugate(), 5.0.real, 1e3.imag, 0x10.real, (1_000).numerator)

    # to_bytes / from_bytes
    print((5).to_bytes(), (1024).to_bytes(2, "big"), (1024).to_bytes(2, "little"))
    print((1024).to_bytes(length=4, byteorder="little"), (-1).to_bytes(2, "big", signed=True))
    print((-129).to_bytes(2, "little", signed=True), (0).to_bytes(0, "big"), big.to_bytes(13, "big"))
    print((127).to_bytes(1, "big", signed=True), (-128).to_bytes(1, "big", signed=True))
    print(int.from_bytes(b"\x00\x05", "big"), int.from_bytes(b"\x00\x05", "little"))
    print(int.from_bytes(b"\xff\xff", "big", signed=True), int.from_bytes(b"\xff\xff", "big"))
    print(int.from_bytes(b"", "big"), int.from_bytes([1, 2], "big"), int.from_bytes(b"\x01\x00"))
    print(int.from_bytes(big.to_bytes(13, "big"), "big") == big, int.from_bytes(bytes=b"\x07", byteorder="little"))
    print(type(I.from_bytes(b"\x01", "big")).__name__, I.from_bytes(b"\x01", "big"))
    print(type(bool.from_bytes(b"\x01", "big")).__name__, bool.from_bytes(b"\x00", "big"))
    show_error(lambda: (256).to_bytes(1, "big"))
    show_error(lambda: (128).to_bytes(1, "big", signed=True))
    show_error(lambda: (-129).to_bytes(1, "big", signed=True))
    show_error(lambda: (-1).to_bytes(1, "big"))
    show_error(lambda: (1).to_bytes(0, "big"))
    show_error(lambda: (1).to_bytes(-1, "big"))
    show_error(lambda: (1).to_bytes(1, "middle"))
    show_error(lambda: (1).to_bytes(1.5, "big"))
    show_error(lambda: int.from_bytes("ab", "big"))
    show_error(lambda: int.from_bytes(b"ab", "middle"))
    show_error(lambda: int.from_bytes())
    show_error(lambda: (1).conjugate(2))
    show_error(lambda: int.conjugate(1.5))


def floats():
    for x in (2.5, -0.0, 1e300, 5e-324, -1.75, 3.0, F(0.5)):
        print(x.real, x.imag, x.conjugate(), type(x.real).__name__, x.is_integer())
        print(x.hex(), float.fromhex(x.hex()) == x, x.as_integer_ratio())
    print((0.0).hex(), (1.0).hex(), (0.1).hex(), (-2.0**-1074).hex(), (2.2250738585072014e-308).hex())
    print(float("inf").hex(), float("-inf").hex(), float("nan").hex(), (1.7976931348623157e308).hex())
    print(float.fromhex("0x1.4p+1"), float.fromhex("  -0X1.8P1 "), float.fromhex("1.8"), float.fromhex("ff"))
    print(float.fromhex(".8"), float.fromhex("0x.8p-1"), float.fromhex("inf"), float.fromhex("-Infinity"))
    print(float.fromhex("nan"), float.fromhex("0x1p-1074"), float.fromhex("0x1p-1080"), float.fromhex("+0x10"))
    print(type(F.fromhex("0x1p0")).__name__, F.fromhex("0x1p0"))
    print((0.1).as_integer_ratio(), (-0.5).as_integer_ratio(), (0.0).as_integer_ratio(), (1e20).as_integer_ratio())
    show_error(lambda: float("inf").as_integer_ratio())
    show_error(lambda: float("nan").as_integer_ratio())
    show_error(lambda: float.fromhex("0x"))
    show_error(lambda: float.fromhex("1p"))
    show_error(lambda: float.fromhex("g"))
    show_error(lambda: float.fromhex("0x1p+2000"))
    show_error(lambda: float.fromhex(1))
    show_error(lambda: (1.5).hex(1))


ints()
floats()
