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

# > 
# >> code
def never_matches(v: i32 | str) -> i32:
    match v:
        case f64(x):
            return 0
        case [a, b]:
            return a
        case {"k": a}:
            return a
        case 1.5:
            return 1
    return -1
# <<

# >> error:: TypeError: called match pattern must be a class

# the keys of a mapping pattern are checked against the key type of the dict matched, the values
# against its value type, and `**rest` is a dict like the subject
# > 
# >> code
def mapping_keys(d: dict[str, i32]) -> i32:
    match d:
        case {"a": v, **rest}:
            r: i32 = v
            o: dict[str, i32] = rest
            return r
        case {1: v}:
            # the key is not a str: the case does not match, it is not an error, and the value
            # is not known either: the name bound to it keeps the type of its annotation
            v: str = "s"
            s: i32 = v
            return 0
    return -1
# <<

# >> error:: TypeError: expression `s` of type `i32` is not compatible with expression `v` of type `str`

# a class pattern of a builtin type: a single positional sub-pattern captures the value matched,
# narrowed to that type. `bool` is an integer: a case on a `bool | str` keeps the bool
# > 
# >> code
def narrow_builtin(v: i32 | str) -> i32:
    match v:
        case int(x):
            y: str = x
            return 0
        case str() as s:
            t: i32 = s
            return 1
    return -1
# <<

# >> error:: TypeError: expression `y` of type `str` is not compatible with expression `x` of type `int`
# >> error:: TypeError: expression `t` of type `i32` is not compatible with expression `s` of type `str`

# a builtin class pattern that takes more than one positional sub-pattern: python raises
# > 
# >> code
def narrow_builtin_arity(v: i32 | str) -> i32:
    match v:
        case int(a, b):
            return 0
    return -1
# <<

# >> error:: TypeError: int() accepts 1 positional sub-pattern (2 given)

# a class pattern nested in an `as` or in an `|` is analysed against the type its own pattern
# narrows the subject to already: `case str() | bytes() as sb` binds `sb` as a `str | bytes`,
# `case 1 | 2 as t` on a `bool | int | str` keeps the subject (the pattern narrows nothing)
# > 
# >> code
def narrow_or(v: i32 | str | bytes) -> i32:
    match v:
        case str() | bytes() as sb:
            d: i32 = sb
            return 0
        case int() | float() as n:
            e: str = n
            return 1
    return -1
# <<

# >> error:: TypeError: expression `d` of type `i32` is not compatible with expression `sb` of type `str | bytes`
# >> error:: TypeError: expression `e` of type `str` is not compatible with expression `n` of type `i32`

# > 
# >> code
def narrow_or_values(v: bool | int | str) -> i32:
    match v:
        case 1 | 2 as t:
            f: str = t
            return 0
    return -1
# <<

# >> error:: TypeError: expression `f` of type `str` is not compatible with expression `t` of type `bool | int | str`

# a mapping pattern on a subject that is not a mapping: the keys and the values are not known,
# the sub-patterns are not typed and `rest` is a dict of unknown values
# > 
# >> code
def mapping_unknown(d: dict[str, i32] | None) -> i32:
    match d:
        case {"a": v, **rest}:
            r: i32 = v
            o: dict[str, i32] | None = rest
            return r
    return -1
# <<
