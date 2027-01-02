# the natives declare python's parameter names: the positional-or-keyword parameters given
# by keyword move to their position (pow(base=2, exp=3)), with python's errors


def check(label, fn):
    try:
        print(label, "->", repr(fn()))
    except (TypeError, ValueError, LookupError, NotImplementedError) as e:
        print(label, type(e).__name__ + ":", e)


# positional-or-keyword
check("pow kw", lambda: pow(base=2, exp=10))
check("pow mod", lambda: pow(2, 10, mod=7))
check("pow exp mod", lambda: pow(3, exp=4, mod=5))
check("pow missing exp", lambda: pow(2, mod=5))
check("pow missing base", lambda: pow(x=1))
check("pow both", lambda: pow(2, 3, base=1))
check("pow too many", lambda: pow(2, 3, 5, mod=5))
check("round", lambda: round(number=2.567, ndigits=1))
check("round missing", lambda: round(ndigits=1))
check("round both", lambda: round(2.5, number=1))
check("sum start", lambda: sum([1, 2], start=10))
check("sum iterable", lambda: sum(iterable=[1]))
check("sum too many", lambda: sum([1], 2, start=3))
check("int base", lambda: int("ff", base=16))
check("int x", lambda: int(x="1"))
check("int base only", lambda: int(base=10))
check("int too many", lambda: int("3", base=10, x=1))
check("complex", lambda: complex(1, imag=2))
check("complex both", lambda: complex(1, real=2))
check("str", lambda: str(b"x", encoding="ascii"))
check("str both", lambda: str(b"x", "ascii", encoding="ascii"))

# enumerate checks its keywords by their order (python's vectorcall)
check("enumerate", lambda: list(enumerate(iterable="ab", start=3)))
check("enumerate iterable", lambda: list(enumerate(iterable="ab")))
check("enumerate start only", lambda: enumerate(start=1))
check("enumerate twice", lambda: enumerate([1], iterable=[2]))
check("enumerate order", lambda: list(enumerate(start=1, iterable=[2])))
check("enumerate none", lambda: enumerate())
check("enumerate 3", lambda: enumerate([1], 2, 3))

# zip(strict=True)
check("zip", lambda: list(zip([1, 2], [3, 4], [5, 6], strict=True)))
check("zip not strict", lambda: list(zip([1, 2], [3], strict=False)))
check("zip shorter", lambda: list(zip([1, 2], [3], strict=True)))
check("zip longer", lambda: list(zip([1], [3, 4], strict=True)))
check("zip longer 3", lambda: list(zip([1], [3], [5, 6], strict=True)))
check("zip shorter 3", lambda: list(zip([1, 2], [3, 4], [5], strict=True)))
check("zip empty", lambda: list(zip(strict=True)))
check("zip foo", lambda: zip(foo=1))
z = zip("ab", "a", strict=True)
print(next(z))
check("zip next", lambda: next(z))

# methods: python's names, self is the first argument of an unbound call
check("split", lambda: "a b c".split(" ", maxsplit=1))
check("rsplit", lambda: "a b c".rsplit(maxsplit=1))
check("rsplit ws", lambda: "  a  b c  ".rsplit(None, 1))
check("split ws rest", lambda: ["a b  ".split(None, 1), "a  ".split(None, 1), "  a b  ".split(None, 0)])
check("rsplit ws rest", lambda: ["  a b".rsplit(None, 1), "  a".rsplit(None, 1), "  a b  ".rsplit(None, 0)])
check("rsplit sep", lambda: "a,b,c".rsplit(sep=",", maxsplit=1))
check("rsplit empty", lambda: "a".rsplit("", 1))
check("split too many", lambda: "a b c".split(" ", 1, maxsplit=1))
check("split both", lambda: "a b c".split(" ", sep=" "))
check("str.split unbound", lambda: str.split("a,b", sep=","))
check("splitlines", lambda: "a\nb".splitlines(keepends=True))
check("splitlines too many", lambda: "a\nb".splitlines(True, keepends=True))
check("bytes rsplit", lambda: b"a b".rsplit(maxsplit=1))
check("bytes hex", lambda: b"abc".hex(bytes_per_sep=2))
check("bytes hex sep", lambda: b"abc".hex(":", bytes_per_sep=2))
check("bytes translate", lambda: b"abc".translate(table=None))
check("bytes translate delete", lambda: b"abc".translate(None, delete=b"a"))
check("decode", lambda: bytearray(b"ab").decode(errors="strict"))
check("to_bytes", lambda: (1).to_bytes(byteorder="little"))
check("to_bytes both", lambda: (1).to_bytes(2, length=2))
check("from_bytes", lambda: int.from_bytes(b"\x01\x00", byteorder="little", signed=False))
check("from_bytes both", lambda: int.from_bytes(b"\x01\x00", "little", byteorder="little"))
check("from_bytes missing", lambda: int.from_bytes(byteorder="little"))
check("cast", lambda: memoryview(b"abcd").cast(format="B", shape=[2, 2]).tolist())
check("sorted iterable", lambda: sorted(iterable=[1]))
check("sorted 2", lambda: sorted([2, 1], None))
check("sorted key", lambda: sorted([2, 1, 3], key=None, reverse=True))
check("sort positional", lambda: [2, 1].sort(None))
check("float.__round__", lambda: (2.5).__round__(ndigits=1))
check("int.__round__", lambda: (25).__round__(ndigits=-1))

# encode / bytes / bytearray: the errors handler
for err in ["strict", "ignore", "replace", "backslashreplace", "xmlcharrefreplace", "bogus"]:
    check("ascii " + err, lambda: "aé€😀b".encode("ascii", err))
    check("latin-1 " + err, lambda: "aé€😀b".encode("latin-1", errors=err))
check("utf-8 bogus", lambda: "aé".encode("utf-8", "bogus"))
check("ascii bogus unused", lambda: "a".encode("ascii", "bogus"))
check("encode both", lambda: "a".encode("ascii", "strict", errors="x"))
check("encode foo", lambda: "a".encode(encoding="ascii", foo=1))
check("str.encode unbound", lambda: str.encode("é", errors="replace", encoding="ascii"))
check("bytes errors", lambda: bytes("é", "ascii", "replace"))
check("bytes errors kw", lambda: bytes("é", encoding="ascii", errors="xmlcharrefreplace"))
check("bytes errors only", lambda: bytes("é", errors="ignore"))
check("bytes no source", lambda: bytes(errors="ignore"))
check("bytearray errors", lambda: bytearray("é", "ascii", errors="ignore"))

# the same handlers on the decoding side: 'namereplace' and the surrogate handlers are
# encode-only, and latin-1 has no byte to fail on (its errors are never looked up)
for err in ["strict", "ignore", "replace", "backslashreplace", "xmlcharrefreplace", "namereplace",
            "surrogateescape", "surrogatepass", "bogus"]:
    check("ascii decode " + err, lambda: b"h\xff".decode("ascii", err))
    check("utf-8 decode " + err, lambda: b"h\xff".decode("utf-8", errors=err))
    check("latin-1 decode " + err, lambda: b"h\xff".decode("latin-1", errors=err))
check("ascii decode ok", lambda: b"ab".decode("ascii", "namereplace"))
check("ascii decode unused", lambda: b"ab".decode("ascii", "bogus"))
check("decode both", lambda: b"\xff".decode("utf-8", "strict", errors="replace"))
check("decode foo", lambda: b"\xff".decode(errors="replace", foo=1))
check("str decode handler", lambda: str(b"h\xff", "utf-8", errors="namereplace"))

# exec / eval: python 3.13 gives them the keywords globals= and locals= (3.12 rejects them)
g = {}
l = {}
check("exec globals", lambda: exec("x = 1", globals=g))
check("exec locals", lambda: exec("x = 1", {"x": 5}, locals=l))
check("eval globals", lambda: eval("x", globals={"x": 3}))
check("eval both", lambda: eval("x", globals={"x": 3}, locals={}))
check("exec closure", lambda: exec("1", globals=g, closure=None))
check("exec foo", lambda: exec("1", foo=1))
check("exec closure kw", lambda: exec("1", closure=1))
check("eval closure", lambda: eval("1", closure={}))
check("exec both", lambda: exec("1", {}, globals={}))
check("exec unbound", lambda: exec("1", globals={}))
print("exec globals", sorted(g), sorted(l))

# open() is python code (lib/io.py): the keywords are checked by a python call, not by the native
check("open foo", lambda: open("x", foo=1))
check("open both", lambda: open("x", "r", mode="r"))

check("property doc", lambda: property(doc="x").__doc__)

# frozenset methods are frozenset's
check("frozenset.copy", lambda: frozenset.copy)
check("frozenset.union", lambda: frozenset.union)
check("frozenset union kw", lambda: frozenset().union(x=1))
check("frozenset copy", lambda: frozenset([1]).copy())
