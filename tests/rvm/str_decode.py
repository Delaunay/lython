# str(object, encoding, errors) and bytes.decode(encoding, errors)


def show(fn):
    try:
        print(repr(fn()))
    except Exception as err:
        print(type(err).__name__, err)


def show_decoded(fn):
    # like show(), but a decoded lone surrogate is written as the escape python's repr writes
    try:
        s = fn()
        print(repr("".join(c if c.isascii() else ("\\ud%03x" % ord(c) if 0xD800 <= ord(c) <= 0xDFFF else c) for c in s)))
    except Exception as err:
        print(type(err).__name__, err)


class S(str):
    pass


class B(bytes):
    pass


show(lambda: str(b"x", "ascii"))
show(lambda: str(b"x", "ascii", "strict"))
show(lambda: str(b"\xff", "ascii", "replace"))
show(lambda: str(b"\xff", errors="ignore"))
show(lambda: str(object=b"\xc3\xa9", encoding="utf-8"))
show(lambda: str(b"x", encoding="latin-1", errors="strict"))
show(lambda: str(b"\xe9", "latin-1"))
show(lambda: str(B(b"ab"), "ascii"))
show(lambda: str(b"ab", S("ascii"), S("strict")))
show(lambda: str(encoding="ascii"))
show(lambda: str(errors="ascii"))
show(lambda: str(b"abc"))
show(lambda: str(object=5))
show(lambda: str())
show(lambda: (type(S(b"hi", "ascii")).__name__, S(b"hi", "ascii")))
show(lambda: str("a", "ascii"))
show(lambda: str(S("a"), errors="strict"))
show(lambda: str(1, "ascii"))
show(lambda: str([1], errors="ignore"))
show(lambda: str(b"x", 1))
show(lambda: str(b"x", "ascii", 1))
show(lambda: str(b"x", "nope"))
show(lambda: str(b"x", "ascii", "nope"))
show(lambda: str(b"\xff", "ascii", "nope"))
show(lambda: str(b"x", "ascii", "strict", 4))
show(lambda: str(b"x", object=1))
show(lambda: str(b"x", "ascii", encoding="ascii"))
show(lambda: str(b"x", foo=1))
show(lambda: str(b"\xff", "utf-8"))

# the error handlers and the positions of the utf-8 errors
cases = [b"a\xffb", b"\xe2\x82", b"\xe2\x82a", b"\xe2a", b"\xed\xa0\x80", b"\xe0\x80\x80", b"\xf0\x90\x80",
         b"\xf4\x90\x80\x80", b"\xc0\xaf", b"\x80", b"ok\xf0\x9f\x98\x80", b"\xe0\x80", b"\xf0\x9f\x98"]
for c in cases:
    for e in ("strict", "ignore", "replace", "backslashreplace"):
        show(lambda: c.decode("utf-8", e))
    for e in ("surrogateescape", "surrogatepass"):
        show_decoded(lambda: c.decode("utf-8", e))
    show(lambda: c.decode("ascii", "replace"))
    show(lambda: c.decode("ascii", errors="backslashreplace"))
    show(lambda: c.decode("ascii"))
    show_decoded(lambda: c.decode("ascii", "surrogateescape"))
    show(lambda: c.decode("ascii", "surrogatepass"))
    show(lambda: c.decode("latin-1", "surrogateescape"))
    show_decoded(lambda: c.decode("utf-8-sig", "surrogateescape"))
    show(lambda: c.decode("utf-8-sig", "surrogatepass"))
show(lambda: b"abc".decode("utf-8", "bogus"))
show(lambda: b"\xff".decode("utf-8", "bogus"))
show(lambda: b"\xffa".decode(errors="backslashreplace"))
show(lambda: b"\xffa".decode(encoding="utf-8"))
show(lambda: b"\xffa".decode("utf-8", 1))
show(lambda: b"\xffa".decode(1))

# the encode side is left alone: a str holding a lone surrogate (the \uXXXX escapes are not
# rejected) is rejected by every codec there, whatever the handler, with CPython's
# "'utf-8' codec can't encode character '\udcxx' in position 0: surrogates not allowed" --
# nothing of the encode side is comparable, and the decode side above is what this file is about.
