# version=2
# > 
# >> code
match a:
    case [1, 3]:
        return "case 1"
    case 1 | 2:
        return "case 2"
    case ClassName(f, g, h=i):
        return "case 3"
    case j if j > k:
        return "case 4"
    case b as c if c == k:
        return "case 5"
    case _:
        return "case 6"
# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: SyntaxError: 'return' outside function
# >> error:: SyntaxError: 'return' outside function
# >> error:: NameError: name 'ClassName' is not defined
# >> error:: SyntaxError: 'return' outside function
# >> error:: NameError: name 'k' is not defined
# >> error:: SyntaxError: 'return' outside function
# >> error:: NameError: name 'k' is not defined
# >> error:: SyntaxError: 'return' outside function
# >> error:: SyntaxError: 'return' outside function

# > 
# >> code
match lst:
    case []:
        pass
    case [head, *tail]:
        pass
# <<

# >> error:: NameError: name 'lst' is not defined
# > 
# >> code
match dct:
    case {}:
        pass
    case {1: value, **remainder}:
        pass
# <<

# >> error:: NameError: name 'dct' is not defined


# > 
# >> code
def fun(a):
    match a:
        case [1, 3]:
            pass
        case b as c:
            return c
        case d | e:
            return d
        case ClassName(f, g, h=i):
            return f + g + i
        case j if k:
            return j
# <<

# >> call
fun()# <<

# >> error:: NameError: name 'ClassName' is not defined
# >> error:: NameError: name 'k' is not defined

# > 
# >> code
def fun(lst):
    match lst:
        case []:
            pass
        case [head, *tail]:
            pass
# <<

# >> call
fun()# <<

# > 
# >> code
def fun(dct):
    match dct:
        case {}:
            pass
        case {1: value, **remainder}:
            pass
# <<

# >> call
fun()# <<



# > 
# >> code
class Point:
    __match_args__ = "x", "y"
    def __init__(self, x: i32, y: f64):
        self.x = x
        self.y = y

class NoArgs:
    v: str = "a"

def f(p: Point, items: list[i32], t: tuple[i32, str], d: dict[str, f64]) -> f64:
    match p:
        case Point(a, b) as q:
            r: f64 = b + q.y
            s: i32 = a
        case Point(x=c, y=e):
            r2: i32 = c
    match items:
        case [first, *rest]:
            u: i32 = first
            w: list[i32] = rest
    match t:
        case (n, m):
            k: str = m
    match d:
        case {"k": val, **others}:
            z: f64 = val
            o: dict[str, f64] = others
    match p:
        case NoArgs(v):
            pass
        case Point(1, 2, 3):
            pass
        case p(x):
            pass
    match items:
        case [bad]:
            bb: str = bad
    return 1.0
# <<

# >> error:: TypeError: case never matches the type of the subject (Point)
# >> error:: TypeError: NoArgs() accepts 0 positional sub-patterns (1 given)
# >> error:: TypeError: Point() accepts 2 positional sub-patterns (3 given)
# >> error:: TypeError: called match pattern must be a class
# >> error:: TypeError: expression `bb` of type `str` is not compatible with expression `bad` of type `i32`

# the patterns narrow the subject of the case: `case int(x):` on a `i32 | str` runs on the i32,
# `case str() as s:` on the str. A pattern that cannot match the subject is reported
# > 
# >> code
def narrow(v: i32 | str) -> i32:
    match v:
        case int(x):
            return x
        case str() as s:
            return 0
        case 1 | "a":
            return 0
    return -1
# <<

# >> call
narrow(1)

# a value pattern of another type never matches the subject
# > 
# >> code
def bad_value(v: i32 | str) -> i32:
    match v:
        case f64(x):
            return x
    return -1
# <<

# >> call
bad_value(1)

# >> error:: TypeError: case never matches the type of the subject (i32 | str)

# a class pattern on a value of another type never matches it either
# > 
# >> code
class Shape:
    __match_args__ = "x", "y"
    def __init__(self, x: i32, y: i32):
        self.x = x
        self.y = y

def bad_class(v: i32 | str) -> i32:
    match v:
        case Shape(a, b):
            return a + b
    return -1
# <<

# >> call
bad_class(1)

# >> error:: TypeError: case never matches the type of the subject (i32 | str)

# a sequence pattern on a value that is not a sequence never matches it
# > 
# >> code
def bad_sequence(v: i32 | str) -> i32:
    match v:
        case [a, b]:
            return a
    return -1
# <<

# >> call
bad_sequence(1)

# >> error:: TypeError: case never matches the type of the subject (i32 | str)

# a mapping pattern on a value that is not a mapping never matches it
# > 
# >> code
def bad_mapping(v: i32 | str) -> i32:
    match v:
        case {"k": a}:
            return a
    return -1
# <<

# >> call
bad_mapping(1)

# >> error:: TypeError: case never matches the type of the subject (i32 | str)

# a pattern that cannot match any member of the union is reported, the ones it can match are not
# > 
# >> code
def maybe(v: i32 | str | f64) -> i32:
    match v:
        case int(x):
            return x
        case f64(y):
            return int(y)
    return 0
# <<

# >> call
maybe(1)

# >> error:: TypeError: case never matches the type of the subject (i32 | str | f64)
