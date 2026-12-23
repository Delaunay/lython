# bytes and Ellipsis


def show_error(fn):
    try:
        print("no error", fn())
    except Exception as err:
        print(type(err).__name__, err)


def literals():
    a = b"hello"
    print(a, type(a), isinstance(a, bytes), len(a), bool(a), bool(b""))
    print(b"tab\there", b"new\nline", b"back\\slash", b"\x00\x7f\x80\xff", b"it's", b'say "hi"', b"both '\"")
    print(B"upper prefix", rb"raw\d", br"\x41", b"\101\x41")
    print(repr(a), str(a), f"{a}", "%s" % a, [a, b"x"])


def operations():
    a = b"hello world"
    print(a[0], a[-1], a[1:5], a[::-1], a[::2], a[100:], list(b"abc"), [c for c in b"xy"])
    print(a + b"!", b"ab" * 3, 2 * b"cd", b"ab" * 0)
    print(b"lo" in a, 104 in a, 255 in a, b"" in a)
    print(a == b"hello world", a != b"hello", b"abc" < b"abd", b"ab" < b"abc", b"b" > b"abc", b"a" <= b"a")
    print(a == "hello world", hash(b"abc") == hash(b"abc"), {b"k": 1}[b"k"], len({b"a", b"a", b"b"}))
    print(a.decode(), b"caf\xc3\xa9".decode(), b"caf\xe9".decode("latin-1"), a.hex(), b"\x00\xff".hex())
    print(a.startswith(b"hell"), a.endswith(b"world"), a.startswith((b"x", b"he")), a.find(b"o"), a.find(b"z"))
    print(a.find(111), a.count(b"o"), a.count(108), b", ".join([b"a", b"b", b"c"]), a.upper(), b"ABC".lower())
    print(a.split(), b"a,b,,c".split(b","), a.replace(b"l", b"L"))


def conversions():
    print("héllo".encode(), "abc".encode("ascii"), "é".encode("latin-1"), "é".encode().decode("utf-8"))
    print(bytes(), bytes(3), bytes([104, 105]), bytes(range(65, 70)), bytes("é", "utf-8"), bytes(b"copy"))
    show_error(lambda: bytes([256]))
    show_error(lambda: bytes([-1]))
    show_error(lambda: bytes("abc"))
    show_error(lambda: b"a" + "b")
    show_error(lambda: "é".encode("ascii"))
    show_error(lambda: b"\xff".decode())
    show_error(lambda: b"abc"[10])
    show_error(lambda: 300 in b"abc")


def ellipsis():
    e = ...
    print(e, repr(e), type(e), e is Ellipsis, e is ..., e == ..., bool(...), [..., 1])

    def stub():
        ...

    print(stub())
    print(str(...), f"{...}", {...: 1}[Ellipsis])


literals()
operations()
conversions()
ellipsis()
