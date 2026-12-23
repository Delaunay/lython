# bytes % args and bytes.fromhex
print(b"%d-%s-%x|%5b|%r" % (5, b"ab", 255, b"x", b"q"))
print(b"%(a)s=%(n)03d" % {b"a": b"key", b"n": 7} if False else b"%s %%" % b"only")
print(b"\xff%s" % b"\xfe", b"%c%c" % (65, b"B"[0]))
print(bytes.fromhex("de ad BEEF"), b"\xde\xad".hex(), bytes.fromhex(""))
for bad in [lambda: b"%s" % 5, lambda: bytes.fromhex("zz"), lambda: bytes.fromhex("abc")]:
    try:
        bad()
    except (TypeError, ValueError) as e:
        print(type(e).__name__, e)
