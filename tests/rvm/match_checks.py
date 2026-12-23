# class patterns check __match_args__, mapping patterns check duplicate keys
class P:
    __match_args__ = ("x",)
    def __init__(self, x, y):
        self.x = x
        self.y = y

def too_many(p):
    match p:
        case P(a, b):
            return a, b
    return None

try:
    print(too_many(P(1, 2)))
except TypeError as e:
    print("TypeError", e)

class Q:
    def __init__(self):
        self.x = 1

try:
    match Q():
        case Q(a):
            print("matched", a)
except TypeError as e:
    print("TypeError", e)

class NS:
    a = "k"
    b = "k"

def dup_values(m):
    match m:
        case {NS.a: 1, NS.b: 2}:
            return "matched"
    return "no"

try:
    print(dup_values({"k": 1}))
    print(dup_values({"k": 1, "z": 2}))
except ValueError as e:
    print("ValueError", e)

def mapping(m):
    match m:
        case {"x": 1, -1: y, **rest}:
            return y, rest
        case {NS.a: v}:
            return v
    return None

print(mapping({"x": 1, -1: 5, "z": 3}), mapping({"k": 7}), mapping([]))

class Pt:
    __match_args__ = ("x", "y")
    def __init__(self, x, y):
        self.x = x
        self.y = y

match Pt(1, 2):
    case Pt(a, b):
        print("pt", a, b)

class Bad:
    __match_args__ = ["x"]
    x = 1
try:
    match Bad():
        case Bad(v):
            pass
except TypeError as e:
    print("TypeError", e)
