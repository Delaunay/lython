import json
from json import JSONDecodeError, JSONDecoder, JSONEncoder
import json.decoder
import json.encoder
import json.scanner

# dumps: the scalars and containers
print(json.dumps(None), json.dumps(True), json.dumps(False), json.dumps(0), json.dumps(-12))
print(json.dumps(1.5), json.dumps(0.1), json.dumps(1e16), json.dumps(1e-5), json.dumps(-0.0), json.dumps(3.0))
print(json.dumps(10 ** 30), json.dumps(-(2 ** 64)))
print(json.dumps(float("nan")), json.dumps(float("inf")), json.dumps(float("-inf")))
print(json.dumps("abc"), json.dumps(""), json.dumps('q"b\\s/'), json.dumps("\n\t\r\b\f\x00\x1f\x7f"))
print(json.dumps("é€😀"), json.dumps("é€😀", ensure_ascii=False))
print(json.dumps("\ud800"), json.dumps(["\udc00x"]))
print(json.dumps([1, "a", None, [2, [3, []]], {}]))
print(json.dumps((1, 2)), json.dumps([]), json.dumps(()), json.dumps({}))
print(json.dumps({"a": 1, "b": [1, 2], "c": {"d": None}}))

# keys
print(json.dumps({1: "int", 2.5: "float", True: "t", False: "f", None: "n", "s": "str"}))
print(json.dumps({float("nan"): 1, float("inf"): 2}))
print(json.dumps({10 ** 20: 1}))
try:
    json.dumps({(1, 2): 3})
except TypeError as e:
    print("TypeError", e)
print(json.dumps({(1, 2): 3, "k": 4}, skipkeys=True))
print(repr(json.dumps({(1, 2): 3}, skipkeys=True)), repr(json.dumps({(1, 2): 3}, skipkeys=True, indent=2)))

# separators, indent, sort_keys
data = {"z": [1, 2, {"y": None, "x": [True, False]}], "a": {"b": "c"}, "m": [], "n": {}}
print(json.dumps(data, separators=(",", ":")))
print(json.dumps(data, sort_keys=True))
print(json.dumps(data, indent=2))
print(json.dumps(data, indent=0))
print(json.dumps(data, indent="\t", sort_keys=True))
print(json.dumps(data, indent=-1))
print(json.dumps([1, [2]], indent=3, separators=(" ,", " => ")))
print(json.dumps({"b": 1, "a": 2, "c": 3}, sort_keys=True, indent=1))
try:
    json.dumps({1: 1, "a": 2}, sort_keys=True)
except TypeError as e:
    print("TypeError", e)

# allow_nan
for v in (float("nan"), float("inf"), [float("-inf")], {"k": float("nan")}, {float("inf"): 1}):
    try:
        json.dumps(v, allow_nan=False)
    except ValueError as e:
        print("ValueError", e)
print(json.dumps(1.5, allow_nan=False))

# default and unserializable values
class Point:
    def __init__(self, x, y):
        self.x = x
        self.y = y

try:
    json.dumps(Point(1, 2))
except TypeError as e:
    print("TypeError", e)
try:
    json.dumps({"a": [1, {2, 3}]})
except TypeError as e:
    print("TypeError", e)
print(json.dumps([Point(1, 2), {"p": Point(3, 4)}], default=lambda o: {"x": o.x, "y": o.y}))
print(json.dumps({1, 2, 3}, default=sorted))
print(json.dumps(b"x" if False else [1], default=str))


class PointEncoder(json.JSONEncoder):
    def default(self, o):
        if isinstance(o, Point):
            return [o.x, o.y]
        if isinstance(o, complex):
            return {"re": o.real, "im": o.imag}
        return super().default(o)


print(json.dumps({"p": Point(1, 2), "c": 1 + 2j}, cls=PointEncoder))
print(PointEncoder(indent=1).encode([Point(0, 0)]))
try:
    json.dumps(object(), cls=PointEncoder)
except TypeError as e:
    print("TypeError", e)

# circular references
lst = [1]
lst.append(lst)
try:
    json.dumps(lst)
except ValueError as e:
    print("ValueError", e)
dct = {}
dct["self"] = dct
try:
    json.dumps(dct)
except ValueError as e:
    print("ValueError", e)


class Loop:
    pass


try:
    json.dumps(Loop(), default=lambda o: o)
except ValueError as e:
    print("ValueError", e)
shared = [1, 2]
print(json.dumps([shared, shared, {"s": shared}]))

# subclasses of the builtin types
class MyInt(int):
    def __repr__(self):
        return "MyInt!"


class MyFloat(float):
    def __repr__(self):
        return "MyFloat!"


class MyStr(str):
    pass


class MyList(list):
    pass


class MyDict(dict):
    pass


print(json.dumps([MyInt(5), MyFloat(2.5), MyStr("s"), MyList([1, 2]), MyDict(a=1)]))
print(json.dumps({MyStr("k"): MyInt(1), MyInt(3): 4, MyFloat(1.5): 5}))
try:
    json.dumps(MyFloat("nan"), allow_nan=False)
except ValueError as e:
    print("ValueError", e)


class ItemsDict(dict):
    def items(self):
        return [("overridden", 1)]


print(json.dumps(ItemsDict(a=1)))

# JSONEncoder
enc = JSONEncoder()
print(enc.encode({"a": [1, 2]}), enc.encode("x"), enc.item_separator, enc.key_separator)
print(list(enc.iterencode([1, {"a": None}])))
print(list(JSONEncoder(indent=2).iterencode({"a": [1]})))
print(JSONEncoder(separators=(";", "=")).encode({"a": [1, 2]}))
print(json.encoder.encode_basestring("é\n"), json.encoder.encode_basestring_ascii("é\n"))
try:
    json.encoder.encode_basestring_ascii(3)
except TypeError as e:
    print("TypeError", e)

# loads: the values
print(json.loads("null"), json.loads("true"), json.loads("false"), json.loads(" 12 "), json.loads("-0"))
print(json.loads("1.5"), json.loads("-2.5e3"), json.loads("1E2"), json.loads("1e-2"), json.loads("0.0"))
print(json.loads("123456789012345678901234567890"), json.loads("-123456789012345678901234567890"))
print(json.loads("NaN"), json.loads("Infinity"), json.loads("-Infinity"))
print(repr(json.loads('"a\\"b\\\\c\\/d\\b\\f\\n\\r\\t"')), json.loads('"\\u00e9\\u20ac\\ud83d\\ude00"'))
print(repr(json.loads('"\\ud800"')), repr(json.loads('"\\ud800\\u0041"')), repr(json.loads('"\\udc00\\ud800"')))
print(json.loads('"é€😀"'), json.loads('["é", "x"]'))
print(json.loads('{"a": [1, 2, {"b": null}], "c": "d", "a": 3}'))
print(json.loads(' [ 1 , [ ] , { } , [ [ ] ] ] '))
print(json.loads("\t\n\r [1]\n"))
print(json.loads(b'{"bytes": [1]}'), json.loads(bytearray(b"[2]")), json.loads(b'\xef\xbb\xbf["bom"]'))
print(json.loads('"a\x01b"', strict=False), repr(json.loads('"\t"', strict=False)))

# hooks
print(json.loads('{"a": 1, "b": {"c": 2}}', object_hook=lambda d: sorted(d.items())))
print(json.loads('{"b": 1, "a": 2, "b": 3}', object_pairs_hook=lambda pairs: pairs))
print(json.loads('{"a": {"b": 1}}', object_pairs_hook=lambda p: ("pairs", p), object_hook=lambda d: "hook"))
print(json.loads('[1.5, 2, 3e2]', parse_float=lambda s: ("float", s)))
print(json.loads('[1.5, 2, -30]', parse_int=lambda s: ("int", s)))
print(json.loads('[NaN, Infinity, -Infinity]', parse_constant=lambda s: s.lower()))
print(json.loads('[1.25, 2]', parse_float=str, parse_int=float))
order = []


def trace(kind):
    def hook(v):
        order.append((kind, v))
        return v
    return hook


json.loads('[{"a": 1.5, "b": [2, {"c": 3.5}]}, 4]', object_hook=trace("obj"), parse_float=trace("float"),
           parse_int=trace("int"))
print(order)

# errors
cases = ["", " ", "[", "[1", "[1,", "[1,]", "{", '{"a"', '{"a":', '{"a":1', '{"a":1,', '{"a":1,}', "{1:2}",
         '"abc', '"a\\x"', '"\\u12"', '"\\u12zz"', '"a\nb"', "1 2", "tru", "nul", "-", "-a", "01", "1.", "1.e5",
         "1e", "[1 2]", '{"a" 1}', '["a","b" "c"]', "﻿[]", '"\\', '"\\u', "[-]", '{"a":1 "b":2}', "infinity",
         "[1}", '{"a":1]', '"\\u1234', '"ab\\ud800\\u12"', '"\\ud800\\udc00', "[1,\n 2,\n x]", '["é", x]',
         "\n\n  ]", "[1] x"]
for s in cases:
    try:
        json.loads(s)
        print(repr(s), "no error")
    except JSONDecodeError as e:
        print(repr(s), "|", e, "|", e.msg, e.pos, e.lineno, e.colno, e.doc == s)
try:
    json.loads("[")
except ValueError as e:
    print(type(e).__name__, isinstance(e, ValueError), e.args)
try:
    json.loads(3)
except TypeError as e:
    print("TypeError", e)
try:
    json.loads('[1.5]', parse_float=lambda s: 1 / 0)
except ZeroDivisionError as e:
    print("ZeroDivisionError", e)
print(JSONDecodeError("msg", "ab\ncd", 4).args, JSONDecodeError("msg", "ab\ncd", 4).colno)
try:
    json.loads("[" * 100000)
except RecursionError as e:
    print("RecursionError", e)

# JSONDecoder
dec = JSONDecoder()
print(dec.decode('{"a": [1, 2]}'), dec.raw_decode('[1, 2] tail'), dec.raw_decode('xx "s" ', 3))
print(json.decoder.scanstring('ab"cd', 0), json.decoder.scanstring('xé"cd', 1), json.decoder.scanstring("a\\nb\"", 0))
scan = json.scanner.make_scanner(dec)
print(scan('[1, "é", 2] x', 0), scan(' 5', 1))
try:
    scan("x", 0)
except StopIteration as e:
    print("StopIteration", e.value)
try:
    dec.raw_decode("  ")
except JSONDecodeError as e:
    print("JSONDecodeError", e)


class UpperDecoder(JSONDecoder):
    def __init__(self, **kw):
        super().__init__(object_hook=self.upper, **kw)

    def upper(self, d):
        return {k.upper(): v for k, v in d.items()}


print(json.loads('{"a": {"b": 1}}', cls=UpperDecoder))
print(json.loads('[1, 2]', cls=JSONDecoder, parse_int=lambda s: int(s) * 10))


class RawDecoder(JSONDecoder):
    def raw_decode(self, s, idx=0):
        obj, end = super().raw_decode(s, idx)
        return ("raw", obj), end


print(json.loads("[7]", cls=RawDecoder))

# round trips
docs = [{"name": "lython", "tags": ["vm", "json"], "n": 3, "pi": 3.14159, "ok": True, "none": None},
        [[], {}, [[{}]], "é ", -1e300, 2 ** 70, 0.30000000000000004],
        "plain"]
for doc in docs:
    for opts in ({}, {"indent": 4}, {"ensure_ascii": False}, {"sort_keys": True, "separators": (",", ":")}):
        text = json.dumps(doc, **opts)
        print(json.loads(text) == doc, len(text))

# dump / load to file-like objects


class Sink:
    def __init__(self):
        self.parts = []

    def write(self, s):
        self.parts.append(s)


sink = Sink()
json.dump({"a": [1, 2], "b": None}, sink)
print(sink.parts)
sink = Sink()
json.dump([1, {"k": "v"}], sink, indent=1)
print("".join(sink.parts))


class Source:
    def read(self):
        return '{"from": "read"}'


print(json.load(Source()), json.load(Source(), object_hook=len))
print(json.__all__)
print(json.dumps(json.loads(json.dumps({"deep": [[[[[{"x": [1]}]]]]]})), sort_keys=True))
nested = []
for i in range(500):
    nested = [nested]
print(len(json.dumps(nested)), json.loads(json.dumps(nested)) == nested)
