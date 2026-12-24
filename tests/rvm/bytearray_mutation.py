# bytearray: constructors, item / slice assignment, the mutating methods, operators


def show(label, f):
    try:
        r = f()
        print(label, repr(r))
    except Exception as e:
        print(label, type(e).__name__, e)


print(bytearray(), bytearray(3), bytearray([1, 2]), bytearray(range(97, 100)))
print(bytearray(b"ab"), bytearray(bytearray(b"cd")), bytearray(memoryview(b"ef")), bytearray(iter([65, 66])))
print(bytearray("hé", "utf-8"), bytearray(source=b"kw"), bytearray("x", encoding="ascii"))
show("str", lambda: bytearray("abc"))
show("encoding", lambda: bytearray(1, "utf-8"))
show("negative", lambda: bytearray(-1))
show("float", lambda: bytearray(1.5))
show("bad item", lambda: bytearray([1, 300]))
show("str item", lambda: bytearray(["a"]))

ba = bytearray(b"abcdef")
print(len(ba), ba[0], ba[-1], ba[1:3], ba[::-1], ba[::2], list(ba))
show("index error", lambda: ba[10])
show("index type", lambda: ba["a"])
ba[0] = 65
ba[-1] = 70
print(ba)
show("set range", lambda: ba.__setitem__(0, 256))
show("set bytes", lambda: ba.__setitem__(0, b"a"))
show("set index error", lambda: ba.__setitem__(10, 1))
ba[1:3] = b"XYZW"
print(ba)
ba[::-2] = b"1234"
print(ba)
show("extended size", lambda: ba.__setitem__(slice(None, None, 2), b"12345"))
ba[1:2] = [65, 66]
print(ba)
ba[0:0] = bytearray(b"zz")
print(ba)
ba[0:2] = memoryview(b"QQ")
print(ba)
show("assign int", lambda: ba.__setitem__(slice(0, 2), 5))
show("assign str", lambda: ba.__setitem__(slice(0, 2), "ab"))
ba[1:] = ba
print(ba)
del ba[0]
del ba[::2]
print(ba)
del ba[-2:]
print(ba)
show("del index", lambda: ba.__delitem__(10))

ba = bytearray(b"abc")
ba.append(100)
ba.extend(b"ef")
ba.extend([103, 104])
ba.extend(bytearray(b"i"))
ba.extend(memoryview(b"j"))
ba.insert(0, 95)
ba.insert(-1, 33)
ba.insert(100, 36)
print(ba)
show("append range", lambda: ba.append(256))
show("append bytes", lambda: ba.append(b"a"))
show("extend int", lambda: ba.extend(5))
show("extend str", lambda: ba.extend("ab"))
print(ba.pop(), ba.pop(0), ba.pop(-2), ba)
show("pop range", lambda: ba.pop(100))
show("pop empty", lambda: bytearray().pop())
ba.remove(ord("e"))
show("remove missing", lambda: ba.remove(ord("z")))
print(ba)
ba.reverse()
print(ba)
c = ba.copy()
c.clear()
print(ba, c, c is not ba)
ba.extend(ba)
print(ba)

x = bytearray(b"ab")
y = x
x += b"c"
x += bytearray(b"d")
x += memoryview(b"e")
print(x, y is x)
x *= 2
print(x, y is x)
x *= 0
print(x, y is x)
show("iadd str", lambda: bytearray(b"a").__iadd__("b"))
z = bytearray(b"ab")
try:
    z += z
except BufferError as e:
    print("BufferError", e)
print(bytearray(b"ab") * 2, 3 * bytearray(b"x"), bytearray(b"a") + b"b", b"a" + bytearray(b"b"))
print(type(b"a" + bytearray(b"b")).__name__, type(bytearray(b"a") + b"b").__name__)
print(repr(bytearray(b"a'b")), repr(bytearray(b'a"b')), repr(bytearray(b"a'\"b")), str(bytearray(b"x\x00")))
show("hash", lambda: hash(bytearray(b"a")))
print(bytearray.__hash__, bool(bytearray()), bool(bytearray(b"\x00")))
print(bytearray(b"abc").__alloc__() >= 3, bytearray().__alloc__())
it = iter(bytearray(b"ab"))
print(type(it).__name__, it.__length_hint__(), next(it), list(it))
grow = bytearray(b"a")
for byte in grow:
    if len(grow) < 4:
        grow.append(byte + 1)
print(grow)
print(sorted(bytearray(b"cab")), max(bytearray(b"cab")), bytearray(b"abc").count(98))


class Buf(bytearray):
    def total(self):
        return sum(self)


bb = Buf(b"\x01\x02")
bb.append(3)
print(bb, bb.total(), isinstance(bb, bytearray), type(bb).__name__, len(bb), bb[0:2])


class Named(bytearray):
    def __init__(self, n):
        super().__init__(b"n" * n)


print(Named(3), bytearray.fromhex("61"), Buf.fromhex("6263"))

import collections.abc as abc
import random

print(isinstance(bytearray(), abc.MutableSequence), isinstance(memoryview(b""), abc.Sequence))
print(isinstance(iter(bytearray()), abc.Iterator), issubclass(bytearray, abc.Hashable), issubclass(memoryview, abc.Hashable))
random.seed(bytearray(b"seed"))
x = random.random()
random.seed(b"seed")
print(x == random.random())
