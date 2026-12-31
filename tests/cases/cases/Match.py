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

# >> error:: TypeError: NoArgs() accepts 0 positional sub-patterns (1 given)
# >> error:: TypeError: Point() accepts 2 positional sub-patterns (3 given)
# >> error:: TypeError: called match pattern must be a class
# >> error:: TypeError: expression `bb` of type `str` is not compatible with expression `bad` of type `i32`

# a pattern that can match none of the members of the subject is reported: a sequence pattern on
# a value that is not a sequence, a mapping pattern on a value that is not a mapping
# > 
# >> code
def bad_patterns(v: list[i32] | str) -> i32:
    match v:
        case 1 | "a":
            return 0
        case [a, b]:
            return a
        case {"k": a}:
            return a
    return -1
# <<

# >> call
bad_patterns(1)

# >> error:: TypeError: case never matches the type of the subject (Array[i32] | str)
