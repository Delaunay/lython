s = "hello world"
print(s.find("o", 5), s.find("o", 5, 7), s.rfind("o", 0, 5), s.count("o", 5), s.count("", 2, 4), s.find("", 20), s.find("", 11))
print(s.rindex("l"), s.index("l", 4), "aé€bé".find("é", 2), "aé€bé".rfind("é", 0, 3), "aé€bé".count("é", 1, -1))
print(s.rpartition(" "), "abc".rpartition("x"), s.removeprefix("hel"), s.removesuffix("rld"), s.removesuffix(""))
print("abc_1".isidentifier(), "1abc".isidentifier(), "".isidentifier(), "é_x".isidentifier(), "a-b".isidentifier())
print("abc".isascii(), "é".isascii(), "".isascii(), "ab\n".isprintable(), "ab c".isprintable(), "".isprintable())
print("Hello World".istitle(), "Hello world".istitle(), "HELLO".istitle(), "".istitle(), "A1 B".istitle())
print("Hello ÉtÉ ß".swapcase(), "Straße".casefold(), "a\tbc\td".expandtabs(), "a\tb".expandtabs(4), "x\ty\n\tz".expandtabs(tabsize=2))
print("{a} {b[0]} {c.real:>5}".format_map({"a": 1, "b": [2], "c": 3}))
class D(dict):
    def __missing__(self, k): return "<" + k + ">"
print("{x} {y}".format_map(D(x=1)))
t = str.maketrans("abc", "xyz", "d")
print(sorted(t.items()), "abcdd".translate(t), "héllo".translate({ord("é"): "e", ord("l"): None}))
print(str.maketrans({"a": "1", 98: None}), "abc".translate(str.maketrans({"a": "1", 98: None})))
print("abc".translate([None, None]), "abc".translate({97: 98}))
for bad in [lambda: str.maketrans("ab", "c"), lambda: str.maketrans({"ab": 1}), lambda: "a".translate({97: 1.5}), lambda: "x".rindex("y"), lambda: "a".rpartition("")]:
    try:
        bad()
    except (ValueError, TypeError) as e:
        print(type(e).__name__, e)
print("abcabc".startswith("bc", 1), "abcabc".startswith("bc", 2), "abc".startswith("", 3), "abc".startswith("", 4))
print("abcabc".endswith("ab", 0, 5), "abcabc".endswith(("x", "ca"), 0, 4), "héllo".startswith("llo", 2), "abc".endswith("c", -1))
print("a\nb\r\nc\rd\x0be\x1cf g".splitlines(), "x\ny\n".splitlines(keepends=True), "".splitlines(), "\n".splitlines(True))
