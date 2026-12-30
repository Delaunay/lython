from typing import Any
import re

# the syntax: (pattern, text) searched, the match and its groups
cases: Any = [
    (r"abc", "xxabcxx"), (r"a.c", "a\nc abc"), (r"a.c", "a\nc"), (r"^abc$", "abc"), (r"^b", "a\nb"),
    (r"a$", "a\n"), (r"a\Z", "a\n"), (r"\Aa", "ba"), (r"a|b|c", "xxc"), (r"(a|ab)(c|bcd)(d*)", "abcd"),
    (r"a*", "aaab"), (r"a+", "baaa"), (r"a?b", "ab"), (r"a{2}", "aaaa"), (r"a{2,}", "aaaaa"),
    (r"a{,2}", "aaaa"), (r"a{1,3}", "aaaa"), (r"a{,}", "aa"), (r"a{", "a{"), (r"a{1", "a{1"), (r"a{x}", "a{x}"),
    (r"a{}", "a{}"), (r"x{1,2}?", "xxx"), (r"a*?b", "aaab"), (r"a+?", "aaa"), (r"a??b", "ab"),
    (r"a*+a", "aaa"), (r"a++b", "aab"), (r"(?:ab)++c", "ababc"), (r"a?+a", "a"), (r"(?>a|ab)c", "abc"),
    (r"(?>a*)b", "aab"), (r"[abc]+", "xcbax"), (r"[^abc]+", "abxyc"), (r"[a-z0-9_]+", "!!ab_9!"),
    (r"[]a]+", "]a]b"), (r"[^]a]+", "]ab"), (r"[a-]+", "a-a"), (r"[-a]+", "-a"), (r"[\]]", "]"),
    (r"[\d\s]+", "a1 2b"), (r"[\w.-]+@[\w.-]+", "mail: john.doe@ex-ample.com!"), (r"[\x41-\x43]+", "ABCD"),
    (r"\d+", "abc123def"), (r"\D+", "123abc456"), (r"\s+", "a \t\n\r\f\vb"), (r"\S+", "  ab  "),
    (r"\w+", "  héllo_1 "), (r"\W+", "ab, cd"), (r"\bfoo\b", "a foo b"), (r"\Bfoo", "afoo"),
    (r"\bfoo", "afoo foo"), (r"(\w+)\s\1", "hello hello"), (r"(?P<w>\w)(?P=w)", "abccd"),
    (r"(a)(b)?(c)", "ac"), (r"(a)|(b)", "b"), (r"((a)|b)+", "ab"), (r"(a*)*", "aaa"), (r"(a*)+", "b"),
    (r"(a|b)*?c", "abc"), (r"(?:(a)|b)*", "ab"), (r"(?:(a)|(b))*", "ab"), (r"(\d)(?=x)", "1y2x"),
    (r"(?!a)\w", "ab"), (r"(?<=a)b", "ab"), (r"(?<!a)b", "abcb"), (r"(?<=(a))b", "ab"), (r"(?<=\d{2})x", "1x22x"),
    (r"(?<=a|b)c", "bc"), (r"(?=(\w+))\w", "abc"), (r"(a)?(?(1)b|c)", "ac"), (r"(a)?(?(1)b|c)", "c"),
    (r"(?P<q>')?x(?(q)')", "'x'"), (r"(a)?b(?(1)c)", "bc"), (r"(?i)abc", "xABCx"), (r"(?i:a)b", "Ab AB"),
    (r"(?m)^b$", "a\nb\nc"), (r"(?s).+", "a\nb"), (r"(?x) a b # comment", "ab"),
    (r"(?x)[ ]a", " a"), (r"(?x)a\ b", "a b"), (r"(?a)\w+", "héllo"), (r"(?-i:a)", "a"),
    (r"(?i)(?-i:a)A", "aA"), (r"(?#comment)x", "x"), (r"\x41é\U0001F600", "Aé😀"), (r"\101\0", "A\0"),
    (r"\n\t\\", "\n\t\\"), (r"\.\*\+", ".*+"), (r"[.*+?]+", "a.*+?b"), (r"é+", "ééé"), (r"(?i)É", "é"),
    (r"(?i)[a-c]+", "xABCx"), (r"(?i)[^a]", "A"), (r"(?i)\w+", "ÀÉÎ"), (r"(?i)ß", "ß"), (r"(?i)k", "K"),
    (r"(?i)(a)\1", "aA"), (r"x*", ""), (r"", "abc"), (r"$", "abc"), (r"^", ""), (r"\b", ""), (r"\B", ""),
    (r"(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)\11", "abcdefghijkk"), (r"[\s\S]+", "a\nb"), (r".*?x", "aaxbx"),
    (r"(\d+)-(\d+)", "tel 12-345"), (r"\$\d+\.\d\d", "cost $12.50"), (r"[^\W\d_]+", "ab12_cd"),
    (r"(?P<year>\d{4})-(?P<month>\d\d)", "on 2024-05-17"), (r"(\w)(\w)?(?(2)\2|!)", "a! bb"),
    (r"(?:a|b)*?c", "ababc"), (r"(a+|b+)*c", "aabbc"), (r"(?:x|xy)+z", "xyxz"),
]
for pattern, text in cases:
    m = re.search(pattern, text)
    if m is None:
        print(repr(pattern), None)
    else:
        print(repr(pattern), m.span(), repr(m.group()), m.groups(), m.lastindex, m.lastgroup)

# match / fullmatch / pos / endpos
p = re.compile(r"\d+")
print(p.match("12ab"), p.match("ab12"), p.match("ab12", 2), p.fullmatch("123"), p.fullmatch("123a"))
print(p.search("ab12cd34", 4), p.search("ab12cd34", 0, 3), p.search("ab12", -5), p.search("ab12", 10))
print(re.fullmatch(r"a|ab", "ab"), re.fullmatch(r"a*?", "aaa"), re.compile("x").fullmatch("ax", 1))
m = re.compile(r"(?<=a)b").search("ab", 1)
print(m, m.pos, m.endpos, re.compile("^b").search("ab", 1), re.compile("a$").search("ab", 0, 1))
print(re.compile(r"\bb").search("ab", 1), re.compile(r"b\b").search("abc", 0, 2))

# Match objects
m = re.match(r"(?P<first>\w+) (?P<last>\w+)(?P<x>!)?", "Jane Doe")
print(m.group(0), m.group(1, 2), m.group("first"), m["last"], m[0], m.group("x"))
print(m.groups(), m.groups("-"), m.groupdict(), m.groupdict(0))
print(m.start(), m.end(), m.span(), m.start(2), m.end("last"), m.span("x"), m.regs)
print(m.lastindex, m.lastgroup, m.re, m.string, m.pos, m.endpos, bool(m))
print(m.expand(r"\2, \1 (\g<first>) \g<0>"), repr(m.expand(r"[\g<x>]\n")))
for bad in (3, -1, "nope", 1.5, None):
    try:
        m.group(bad)
    except IndexError as e:
        print("IndexError", e)
print(m.group(True), m.span(False))
print(repr(re.match("a", "a")), repr(re.match("(a)(b)", "ab")), repr(re.search("x+", "axxx")))
print(repr(re.match(b"a", b"a")), repr(re.match("", "")))
print(type(m).__name__, type(m).__module__, type(re.compile("a")).__name__, re.Match is type(m), re.Pattern)
try:
    re.Match()
except TypeError as e:
    print("TypeError", e)

# Pattern objects
for pattern, flags in [("a", 0), ("a", re.I), ("a", re.I | re.M | re.S | re.X), ("a", re.A), (b"a", 0),
                       (b"a", re.I | re.L), ("a", re.U), ("a" * 250, 0), ("it's", 0), ("a\nb", re.DEBUG * 0)]:
    p = re.compile(pattern, flags)
    print(repr(p)[:80], p.flags, p.groups, p.pattern == pattern)
p = re.compile(r"(?P<a>x)(y)(?P<b>z)")
print(p.groupindex, p.groups, p == re.compile(r"(?P<a>x)(y)(?P<b>z)"), p == re.compile("x"), hash(p) == hash(re.compile(p.pattern)))
print(re.compile(p) is p, re.compile("(?i)a").flags, re.compile("(?a)a").flags, re.compile(b"(?L)a").flags)
try:
    re.compile(p, re.I)
except ValueError as e:
    print("ValueError", e)

# flags
print(re.I, re.IGNORECASE, re.M, re.S, re.X, re.A, re.U, re.L, re.NOFLAG, re.T, re.DEBUG)
print(repr(re.I | re.M), int(re.I | re.M), re.I | re.M | re.S, re.RegexFlag(2), re.I & re.M, ~re.I & 0xFFF)
print(re.search("a", "A", flags=re.IGNORECASE), re.match("A", "a", re.I).group(), re.compile("a", 2).flags)

# findall / finditer
print(re.findall(r"\d", "a1b2c3"), re.findall(r"(\w)(\d)", "a1 b2 c"), re.findall(r"(\w)=(\d)?", "a=1 b= c=3"))
print(re.findall(r"(a)|b", "ab"), re.findall("", "abc"), re.findall("x*", "axbxx"), re.findall(r"\b", "ab cd"))
print(re.findall(b"[a-c]+", b"xabcyca"), re.findall("a", "aaaa"), re.compile("a").findall("aaaa", 1, 3))
print([m.span() for m in re.finditer(r"\w+", "ab cd  ef")], [m.group() for m in re.finditer("", "ab")])
print([m.span() for m in re.compile("a").finditer("aaaa", 1, 3)], list(re.finditer("z", "abc")))

# sub / subn
print(re.sub(r"\d", "#", "a1b22"), re.sub(r"(\w+)@(\w+)", r"\2 at \1", "joe@home"), re.sub("a", "b", "aaa", 2))
print(re.sub(r"(?P<n>\d)", r"<\g<n>\g<1>\g<0>>", "x1"), re.sub("x*", "-", "abxd"), re.sub("", "-", "ab"))
print(re.sub("a", r"\n\t\\", "a"), re.sub("a", r"\-", "a"), re.sub("(a)", r"\1\0\01", "a"), re.sub("a", r"\101", "a"))
print(re.sub(r"\w+", lambda m: m.group().upper(), "ab cd"), re.sub("a", lambda m: None, "bab"))
print(re.subn(r"\s+", " ", "a  b   c"), re.subn("x", "y", "abc"), re.subn("a", "b", "aaa", count=2))
print(re.sub("(b)?a", r"[\1]", "ba a"), re.sub(b"a", b"\\x", b"cat") if False else re.sub(b"a", b"x", b"cat"))
print(re.sub("a", "b", "aaa", -1), re.sub("é", "e", "café é"), re.sub("(?i)É", "E", "éÉ"))
counter = []


def repl(m):
    counter.append(m.span())
    return str(len(counter))


print(re.sub(r"\d+", repl, "a10b200c3"), counter)
try:
    re.sub("a", lambda m: 3, "bab")
except TypeError as e:
    print("TypeError", e)

# split
print(re.split(r"\W+", "a, b; c"), re.split(r"(\W+)", "a, b"), re.split(r"\W+", "a, b, c", maxsplit=1))
print(re.split("x*", "axbc"), re.split("", "abc"), re.split(r"(a)|b", "xaybz"), re.split("a", "aaa"))
print(re.split(",", "a,b", -1), re.split(b",", b"a,b,c"), re.split(r"\s", ""), re.split("(?=b)", "abab"))

# escape
print(re.escape("a.b*c?d+e(f)[g]{h}|i^j$k\\l m#n&o~p-q"), re.escape(b"a.b"), re.escape("é_1"))
print(re.match(re.escape("1+1=2?"), "1+1=2?").group())

# bytes, bytearray, memoryview subjects
print(re.search(rb"\w+", b"  ab\xe9 ").group(), re.search(rb"(?i)AB", b"xab").span())
print(re.search(rb"b+", bytearray(b"abbc")).group(), re.findall(rb"b", memoryview(b"abcb")))
print(re.sub(rb"b", b"X", bytearray(b"abc")), re.split(rb"b", bytearray(b"abc")))
for args in [("a", b"a"), (b"a", "a"), ("a", 3), (3, "a")]:
    try:
        re.search(*args)
    except TypeError as e:
        print("TypeError", e)

# the cache and purge
re.purge()
print(re.compile("cached") is re.compile("cached"), re.compile("x", re.I) is re.compile("x", re.I))

# errors: the message, the position, the line and column
errors: Any = ["a(b", "a)b", "(?P<n>a)(?P<n>b)", "(?P<1n>a)", "(?P=missing)", "(?P", "(?Px)", "*a", "a**", "a{2}{3}",
          "[a", "[z-a]", r"[\d-z]", r"\q", r"[\q]", "(?<=a+)b", r"(?<=a*)b", "(?<x)", "(?z)", "(?i", "(?-",
          "(?i-i:a)", "(?L)a", "(?au)a", "a(?i)", r"\1", r"(a)\2", r"(a\1)", "x{2,1}", r"\x4", r"\u12", "(?#abc",
          "(?(2)a|b)", "(?(0)a)", "(?(x)a)", "(a)(?(1)a|b|c)", "abc\n(d", r"\8", "(?", "[]", "(?<", r"\N{x}",
          r"[\x]", r"\777", "^*", r"\b+", "(?<=(?P<g>a)(?P=g))b", "(?P<n>", "a|*", "(?=a)*"]
for pattern in errors:
    try:
        re.compile(pattern)
        print(repr(pattern), "compiled")
    except re.error as e:
        print(repr(pattern), "|", e, "|", repr(e.msg), e.pos, e.lineno, e.colno, e.pattern == pattern)
for pattern in [b"(", b"\\q", b"(?P<\xe9>a)", b"(?u)a"]:
    try:
        re.compile(pattern)
    except re.error as e:
        print(repr(pattern), "|", e, e.pos)
for args in [("a{99999999999}",), ("a", re.L), ("a", re.A | re.U), (b"a", re.U)]:
    try:
        re.compile(*args)
    except (OverflowError, ValueError) as e:
        print(type(e).__name__, e)
try:
    re.compile("(" * 600 + ")" * 600)
except RecursionError as e:
    print("RecursionError")
try:
    re.compile(3)
except TypeError as e:
    print("TypeError", e)
print(isinstance(re.error("x"), Exception), re.error("x").pos, re.error.__module__, str(re.error("m", "abc", 1)))

# template errors
for template in [r"\g<2>", r"\g<x>", r"\g<", r"\g<1", r"\9", r"\q", r"\g<a-b>", r"\g<>"]:
    try:
        re.sub("(?P<a>a)", template, "a")
    except (re.error, IndexError) as e:
        print(repr(template), type(e).__name__, e)

# Scanner


def number(scanner, token):
    return ("NUM", int(token))


scanner = re.Scanner([(r"\d+", number), (r"[a-z]+", lambda s, t: ("ID", t)), (r"\s+", None), (r"(\+)|(-)", lambda s, t: ("OP", t))])
print(scanner.scan("x 12 + abc - 3 ?"))
sc = re.compile(r"\w").scanner("ab c")
print(sc.match(), sc.match(), sc.match(), sc.search(), sc.search())

# a tokenizer: matches at increasing positions of a long text
text = "é" + " ".join(str(i) for i in range(2000))
token = re.compile(r"\s*(\d+)")
pos, total = 1, 0
while True:
    m = token.match(text, pos)
    if not m:
        break
    total += int(m.group(1))
    pos = m.end()
print(total, pos == len(text))

# long texts
long = "ab" * 50000
print(len(re.search("(?:ab)*", long).group()), len(re.findall("ab", long)), re.search("(a|b)*c", "ab" * 20))
print(len(re.sub("a", "x", long)), re.match(".*", long).end(), re.fullmatch(r"(?:a|b)+", long) is not None)
print(re.search(r"(\w+)@", "x" * 5000 + "@").span())
