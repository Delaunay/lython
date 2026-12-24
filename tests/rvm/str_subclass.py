# user subclasses of str
class S(str):
    def shout(self):
        return self.upper() + "!"


s = S("abc")
print(s, repr(s), type(s).__name__, type(s) is S, isinstance(s, str), isinstance(s, S))
print(s.shout(), type(s.upper()).__name__, type(s.strip()).__name__, type(s[0:2]).__name__)
print(s + "d", "x" + s, type(s + "d").__name__, s * 2, len(s), s[1], "b" in s)
print(s == "abc", "abc" == s, s != "abc", s < "abd", hash(s) == hash("abc"), s is not str(s))
d = {"abc": 1}
print(d[s], s in d, s in {"abc"}, {s: 2}["abc"], [s].index("abc"), ("abc",).count(s))
print(f"{s}", "%s" % s, "{}".format(s), str(s), type(str(s)).__name__, s.join(["1", "2"]))
s.tag = 5
print(s.tag, s.__dict__, sorted(set([s, "abc", "x"])))
print(type(S()).__name__, repr(S()), S(12), S(b"x"), type(S(s)).__name__)
print(S("a") == S("a"), S("a") is S("a"), max(S("b"), "a"), sorted([S("b"), "a", S("c")]))


class Upper(str):
    def __new__(cls, value):
        return super().__new__(cls, value.upper())

    def __init__(self, value):
        self.original = value


u = Upper("hi")
print(u, u.original, type(u).__name__, u == "HI", str.__new__(Upper, "x"), type(str.__new__(str, 3)).__name__)


class Name(str):
    def __str__(self):
        return "Name:" + self.upper()

    def __repr__(self):
        return "Name(" + super().__repr__() + ")"

    def __eq__(self, other):
        return str.lower(self) == str.lower(other)

    def __hash__(self):
        return hash(self.lower())

    def __lt__(self, other):
        return len(self) < len(other)

    def __add__(self, other):
        return Name(str.__add__(self, other))

    def __len__(self):
        return 99


n = Name("Bob")
print(n, repr(n), str(n), f"{n}", "%s" % n, "{}".format(n), [n])
print(n == "BOB", "bob" == n, n != "BOB", "x" != n, n < "aaaa", "aaaa" > n, n in ["bOb"])
print({n: 1}.get(Name("BOB")), len(n), type(n + "x").__name__, n + "x", "x" + n)
print(sorted([Name("ccc"), Name("a"), Name("bb")]), n.upper(), n[0])
print(str.__eq__(n, "Bob"), str.__eq__(n, 1), str.__lt__(n, "C"), str.__len__(n), str.__str__(n))


class Tagged(str):
    pass


t = Tagged("k")
print({t: 1, "k": 2}, Tagged("k") == "k", repr(Tagged("q")), getattr(t, "upper")())
x = Tagged("upper")
print(getattr("abc", x)(), "abc".startswith(Tagged("a")), "a,b".split(Tagged(",")))
print(int(Tagged("12")) + 1, float(Tagged("1.5")), Tagged("é"), len(Tagged("é")))


# names, keywords, methods returning str, int subclasses with __radd__
class S(str):
    pass


class O:
    pass


o = O()
setattr(o, S("x"), 1)
print(getattr(o, S("x")), hasattr(o, S("x")), o.x, vars(o))
delattr(o, S("x"))
print(hasattr(o, "x"))


def f(a, b=0):
    return a + b


print(f(**{S("a"): 1, "b": 2}), dict(**{S("k"): 3}))
print(S.__mro__, issubclass(S, str), S.__bases__, S("a").__class__.__name__)
print(str.__new__(S, "v").__class__.__name__, type(S("ab") * 2).__name__, type("".join([S("a")])).__name__)
print(S("a,b").split(","), [type(p).__name__ for p in S("a,b").split(",")], S("  x ").strip())
print(S("abc").replace("z", "y"), type(S("abc").replace("z", "y")).__name__, type(S("abc")[:]).__name__)
print(type(str(S("q"))).__name__, type(f"{S('q')}").__name__, type(S("q").__str__()).__name__, S("x") in "xyz")
for ch in S("hi"):
    print(ch, type(ch).__name__)
print({S("a"): 1, S("a"): 2}, len({S("a"), "a", S("a")}), "a" in {S("a"): 0}, list({S("z"): 1})[0].__class__.__name__)
print(S("ab") + S("cd"), type(S("ab") + S("cd")).__name__, "-".join(S("abc")), sorted(S("cba")))


class I(int):
    def __radd__(self, other):
        return "radd"


print(1 + I(2), I(2) + 1, True + I(1), I(10**30) + 0, type(int(I(10**30))).__name__, int(I(5)) == 5)
big = 10**30
print(type(I(big)).__name__, type(big).__name__, I(big) == big)
