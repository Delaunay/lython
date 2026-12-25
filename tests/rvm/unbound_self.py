# the unbound methods of the builtin types check the type of self (python's descriptors)


def check(label, fn):
    try:
        print(label, "->", repr(fn()))
    except TypeError as e:
        print(label, "TypeError:", e)


class S(str):
    pass


check("str.upper(1)", lambda: str.upper(1))
check("str.upper()", lambda: str.upper())
check("str.upper(S)", lambda: str.upper(S("ab")))
check("list.append(tuple)", lambda: list.append((), 1))
check("int.bit_length(str)", lambda: int.bit_length("a"))
check("int.bit_length(bool)", lambda: int.bit_length(True))
check("dict.get(list)", lambda: dict.get([], 1))
check("dict.keys(int)", lambda: dict.keys(1))
check("str.__add__(int)", lambda: str.__add__(1, "a"))
check("str.__len__(int)", lambda: str.__len__(1))
check("list.__len__(tuple)", lambda: list.__len__(()))
check("str.__getitem__(int)", lambda: str.__getitem__(1, 0))
check("object.__init__()", lambda: object.__init__())
check("object.__repr__(1)", lambda: object.__repr__(1)[:12])
check("set.add(frozenset)", lambda: set.add(frozenset(), 1))
check("frozenset.union(set)", lambda: frozenset.union(set(), {1}))
check("set.union(frozenset)", lambda: set.union(frozenset([1]), {2}))
check("str.join(bytes)", lambda: str.join(b"", []))
check("float.hex(int)", lambda: float.hex(1))
check("bytes.hex(str)", lambda: bytes.hex("a"))
check("bytearray.hex(bytes)", lambda: bytearray.hex(b"a"))
check("tuple.index(list)", lambda: tuple.index([1], 1))
check("type.mro(int)", lambda: type.mro(1))
check("BaseException.with_traceback(1)", lambda: BaseException.with_traceback(1, None))
check("int.__new__", lambda: int.__new__(int, 5))
check("int.from_bytes", lambda: int.from_bytes(b"\x01", "big"))
check("dict.fromkeys", lambda: dict.fromkeys("ab"))
check("str.maketrans", lambda: len(str.maketrans("a", "b")))
check("list.__init__(int)", lambda: list.__init__(1))
check("map", lambda: list(map(str.upper, ["a", "b"])))
check("map bad", lambda: list(map(str.upper, ["a", 1])))
