# memoryview: zero copy views of bytes / bytearray, items, slices, casts, release, exports


def show(label, f):
    try:
        r = f()
        print(label, repr(r))
    except Exception as e:
        print(label, type(e).__name__, e)


m = memoryview(b"abcdefgh")
print(m.format, m.itemsize, m.ndim, m.shape, m.strides, m.readonly, m.obj, m.nbytes, m.suboffsets)
print(m.c_contiguous, m.f_contiguous, m.contiguous, len(m), m[0], m[-1], list(m)[:3])
print(m[1:3].tobytes(), m[::-1].tobytes(), m[::2].tolist(), m[::2].strides, m[::2].c_contiguous)
print(bytes(m[::2]), m[::2].hex(), m.hex(":"), m.hex("-", 3), m.hex(" ", -3), m.tobytes("A"))
show("index", lambda: m[10])
show("key", lambda: m["a"])
show("float key", lambda: m[1.5])
show("bool key", lambda: m[True])
show("tuple key", lambda: m[(1,)])
show("tuple slice", lambda: m[(slice(0, 1),)])
show("ellipsis", lambda: m[...])
show("readonly", lambda: m.__setitem__(0, 1))
show("delete", lambda: m.__delitem__(0))
show("order", lambda: m.tobytes("X"))
show("bytes-like", lambda: memoryview("abc"))
show("int", lambda: memoryview(1))
print(type(iter(m)).__name__, 98 in m, b"b" in m, memoryview(object=b"kw").tobytes())

c = m.cast("B", (2, 4))
print(c.shape, c.strides, c.ndim, c.tolist(), c[1, 2], c[-1, -1], c.tobytes())
show("sub-view", lambda: c[1])
show("sub-view tuple", lambda: c[(1,)])
show("3 indices", lambda: c[1, 2, 3])
show("bounds", lambda: c[5, 0])
show("2d slicing", lambda: c[1:2, 0:1])
show("2d iter", lambda: list(c))
r = c[::-1]
print(r.shape, r.strides, r.c_contiguous, r.tolist(), r.tobytes())
print(c[1:].tolist(), c.cast("B").tolist() == list(m))
h = m.cast("H")
print(h.format, h.itemsize, h.shape, h.nbytes, len(h))
show("non-byte cast", lambda: h.cast("I"))
show("product", lambda: m.cast("H", (3,)))
show("format", lambda: m.cast("x"))
show("format bytes", lambda: m.cast(b"B"))
show("shape type", lambda: m.cast("B", 3))
show("shape zero", lambda: m.cast("B", (0, 8)))
show("contiguous", lambda: m[::2].cast("B"))
show("multiple", lambda: m[:7].cast("H"))
show("nd to nd", lambda: c.cast("B", (4, 2)))
print(memoryview(b"\x01\x00").cast("?").tolist(), memoryview(bytes(8)).cast("d").tolist())
print(memoryview(b"\xff" * 8).cast("q").tolist(), memoryview(b"\xff" * 8).cast("Q").tolist())
print(memoryview(b"\xff" * 8).cast("b").tolist(), memoryview(b"\xff" * 8).cast("i").tolist())
print(memoryview(b"\xff" * 4).cast("I").tolist(), memoryview(b"\xff" * 4).cast("h").tolist())
print(memoryview(b"ab").cast("c").tolist(), memoryview(b"ab").cast("c")[0])
z = memoryview(b"ab").cast("H", ())
print(z.ndim, z.shape, z.strides, z.tolist() == z[()], z[...] is z)
show("0-dim len", lambda: len(z))
show("0-dim index", lambda: z[0])
show("0-dim iter", lambda: iter(z))

# writes go through the views
ba = bytearray(b"abcdefgh")
w = memoryview(ba)
w[0] = 65
w[1:3] = b"XY"
w[-2:] = memoryview(b"!?")
w[::4] = bytearray(b"12")
print(ba, w.readonly, w.obj is ba)
show("value", lambda: w.__setitem__(0, 256))
show("type", lambda: w.__setitem__(0, b"a"))
show("structure", lambda: w.__setitem__(slice(0, 2), b"abc"))
show("not bytes", lambda: w.__setitem__(slice(0, 2), 5))
hw = w.cast("h")
hw[0] = -2
show("h range", lambda: hw.__setitem__(0, 40000))
show("h float", lambda: hw.__setitem__(0, 1.5))
print(hw[0], ba[:2])
d = memoryview(bytearray(16)).cast("d")
d[0] = 1.5
d[1] = 2
print(d.tolist())
show("d str", lambda: d.__setitem__(0, "x"))
q = memoryview(bytearray(2)).cast("?")
q[0] = 5
q[1] = []
print(q.tolist())
cc = memoryview(bytearray(2)).cast("c")
cc[0] = b"z"
show("c int", lambda: cc.__setitem__(0, 1))
print(cc.tolist())
big = memoryview(bytearray(8)).cast("Q")
big[0] = 2**64 - 1
print(big[0], big.tolist())
show("Q negative", lambda: big.__setitem__(0, -1))
show("Q too big", lambda: big.__setitem__(0, 2**64))
cw = w.cast("B", (2, 4))
cw[1, 3] = 33
show("2d int set", lambda: cw.__setitem__(0, 1))
show("2d slice set", lambda: cw.__setitem__(slice(0, 1), b"abcd"))
print(ba)
ro = w.toreadonly()
show("toreadonly", lambda: ro.__setitem__(0, 1))
print(ro.readonly, ro.tobytes() == bytes(ba))
ro.release()

# exports: a bytearray can not be resized while a view is held
ba = bytearray(b"abc")
v = memoryview(ba)
for label, f in [
    ("append", lambda: ba.append(1)),
    ("extend", lambda: ba.extend(b"x")),
    ("pop", lambda: ba.pop()),
    ("clear", lambda: ba.clear()),
    ("del", lambda: ba.__delitem__(0)),
    ("grow slice", lambda: ba.__setitem__(slice(0, 1), b"xy")),
    ("iadd", lambda: ba.__iadd__(b"q")),
    ("imul", lambda: ba.__imul__(2)),
]:
    show(label, f)
ba[0:1] = b"z"
ba.reverse()
ba *= 1
print(ba)
s = v[1:]
v.release()
show("still exported", lambda: ba.append(1))
s.release()
ba.append(100)
print(ba, repr(v)[:16], repr(s)[:16])
show("released", lambda: v[0])
show("released len", lambda: len(v))
show("released obj", lambda: v.obj)
show("released format", lambda: v.format)
show("released tolist", lambda: v.tolist())
show("released bytes", lambda: bytes(v))
show("released view", lambda: memoryview(v))
print(v.release(), v == v, v != memoryview(b""))
with memoryview(ba) as cm:
    print(cm[0], cm.readonly)
print(repr(cm)[:17])
ba.append(101)
v2 = memoryview(memoryview(ba))
print(v2.obj is ba, type(v2).__name__)
del v2
ba.append(102)  # the unreachable view releases its export
print(ba)


def make_views():
    return [memoryview(ba)[i:] for i in range(3)]


views = make_views()
show("held views", lambda: ba.append(0))
views = None
ba.append(103)
print(len(ba))

# comparisons and hashing
print(memoryview(b"ab") == b"ab", memoryview(b"ab") == bytearray(b"ab"), memoryview(b"ab") == memoryview(b"ab"))
print(memoryview(b"ab") == [97, 98], memoryview(b"ab") != b"ab", memoryview(b"ab") == memoryview(b"ab").cast("c"))
print(memoryview(b"a\x00b\x00").cast("H") == memoryview(b"ab"), memoryview(b"ab") == memoryview(b"abc"))
print(bytearray(b"ab\x00\x00") == memoryview(b"ab\x00\x00").cast("H"), memoryview(b"a\x00b\x00").cast("H") == bytearray(b"a\x00b\x00"))
print(hash(memoryview(b"ab")) == hash(b"ab"), hash(memoryview(b"abc")[::2]) == hash(b"ac"))
show("hash writable", lambda: hash(memoryview(bytearray(b"a"))))
show("hash format", lambda: hash(memoryview(b"ab").cast("H")))
show("order", lambda: memoryview(b"a") < memoryview(b"b"))
print({memoryview(b"k"): 1}[b"k"])
