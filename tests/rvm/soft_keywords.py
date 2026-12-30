# `match`, `case`, `type` and `_` are soft keywords: they are names outside their statements


class Re:
    def match(self, text):
        return Match(text.split())


class Match:
    def __init__(self, groups):
        self.groups = groups

    def group(self, i):
        return self.groups[i - 1]


# `match` holds values of several types here: the program declares it `Any` (the rule of the
# one name, one type would otherwise reject the retyping of the name)
from typing import Any

re = Re()
match: Any = re.match("hello world")
print(match.group(1), match.group(2))
match = 1
print(match)
match += 2
print(match)
match, rest = 4, 5
print(match, rest)
match: int = 6
print(match)
match = [1, 2, 3]
print(match[0], match[1:])
match[0] = 10
print(match)
match = {"a": 1}
print(match["a"])
match = lambda x: x * 2
print(match(3))
print(match(4) - 1)
match = 7
print(-match, match - 1, match * 2, match if match else 0)
case = 8
print(case, case + 1)
type = 9
print(type)
del type
_ = 10
print(_)


def f(match, case=0):
    return match + case


print(f(1, case=2), f(match=3))


class C:
    match = "attr"

    def case(self):
        return "method"


print(C.match, C().case())


def kind(match):
    match match:
        case [case, *_]:
            return "seq " + str(case)
        case {"match": match}:
            return "map " + str(match)
        case str() as case:
            return "str " + case
        case _:
            return "other"


print(kind([1, 2]), kind({"match": 3}), kind("s"), kind(4))

match (1, 2):
    case (a, b):
        print("tuple", a, b)

match -1:
    case -1:
        print("negative")

match [1]:
    case [x]:
        print("list", x)

match *[1, 2], 3:
    case [a, b, c]:
        print("star", a, b, c)

match 1, 2:
    case [a, b, c]:
        print("star", a, b, c)

match (lambda: 1)():  # a comment
    case 1:
        print("lambda")

match = lambda: 5
print(match())


def match_args(*match):
    return len(match)


print(match_args(1, 2))

# the lookahead reads past f-strings
w = 4
match (f"{w}"):
    case "4":
        print("fstring paren")

match [f"{w:>{w}}", f"{w!r}"]:
    case ["   4", "4"]:
        print("fstring list")

match (f"""{w}
:"""):
    case "4\n:":
        print("fstring triple")


def match(*args):
    return args


print(match(f"{w}:"), match[0] if False else 0)
