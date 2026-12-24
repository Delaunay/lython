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

# bytes % mapping: the keys are bytes
print(b"%(k)s" % {b"k": b"v"}, b"%(a)s=%(n)03d" % {b"a": b"key", b"n": 7})
print(b"%(k)r %(k)s %(k)b %(k)a" % {b"k": b"v"}, b"%(\xe9)s" % {b"\xe9": b"x"})
print(b"%(k)d|%(k)5.1f|%(k)x|%(br)s" % {b"k": 42, b"br": b"BR"}, b"%(a)c%(b)c" % {b"a": 65, b"b": b"B"})
print(b"%()s" % {b"": b"e"}, b"%(a(b)s)s" % {b"a(b)s": b"z"}, b"%r" % {b"a": b"x"}, b"abc" % {b"a": 1})
print(b"%c|%c|%-3c|" % (b"A", 233, b"z"), "%(a(b)s)s" % {"a(b)s": "z"})
for bad in [lambda: b"%(k)s" % {"k": b"v"}, lambda: b"%(k)s" % {b"k": 1}, lambda: b"%(a)s %(b)s" % {b"a": b"x"},
            lambda: b"%(a)s %r" % {b"a": b"x"}, lambda: b"%s" % {b"a": b"x"}, lambda: b"%(a)s" % (b"x",),
            lambda: b"%(a)5" % {}, lambda: b"%(a)" % {b"a": 1}, lambda: b"%(a(b)s" % {b"a(b": 1},
            lambda: "%(a(b)s" % {"a(b": 1}, lambda: b"%c" % (b"AB",), lambda: b"%c" % 256, lambda: b"%c" % -1,
            lambda: b"%c" % "a", lambda: b"%(a)*d" % {b"a": 1}]:
    try:
        print(bad())
    except (TypeError, ValueError, KeyError, OverflowError) as e:
        print(type(e).__name__, e)
# the * width / precision, positional conversions with a mapping (str and bytes)
print("%*d|%-*d|%.*f|" % (-4, 1, 3, 2, -1, 1.5), b"%*d|%.*f|" % (-3, 7, 2, 1.0), "%r %(a)s" % {"a": "x"})
for bad in [lambda: "%(a)s %r" % {"a": "x"}, lambda: "%(a)*d" % {"a": 1}, lambda: "%r %r" % {"a": 1},
            lambda: "%*d" % ("a", 1), lambda: "%.*f" % (1.5, 1), lambda: b"%*d" % (b"a", 1),
            lambda: b"%r %(a)s %r" % {b"a": b"x"}]:
    try:
        print(bad())
    except TypeError as e:
        print(type(e).__name__, e)
