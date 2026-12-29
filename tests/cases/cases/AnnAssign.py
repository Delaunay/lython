# version=2
# > 
# >> code
a: bool = True# <<

# > 
# >> code
a: int = 1# <<

# > 
# >> code
a: isnt = 1# <<

# >> error:: NameError: name 'isnt' is not defined
# > 
# >> code
a: f32 = 2.0# <<

# >> error:: TypeError: expression `a` of type `f32` is not compatible with expression `2.0` of type `f64`

# > 
# >> code
def fun() -> bool:
    a: bool = True
    return a
# <<

# >> call:: fun()
# >> result:: True
# >> type:: bool

# > 
# >> code
def fun() -> i32:
    a: i32 = 1
    return a
# <<

# >> call:: fun()
# >> result:: 1
# >> type:: i32

# > 
# >> code
def fun() -> f64:
    a: f64 = 2.0
    return a
# <<

# >> call:: fun()
# >> result:: 2.0
# >> type:: f64


# > case: VM_AnnAssign
# >> code
def fun(a: i32) -> i32:
    b: i32 = 3
    b: i32 = a * b
    return b
# <<

# >> call:: fun(2)
# >> result:: 6
# >> type:: i32

# > sema: generic list annotation
# >> code
a: list[i32] = [1, 2]
# <<

# >> type:: Array[i32]

# > sema: generic dict annotation
# >> code
a: Dict[str, f64] = {"a": 1.0}
# <<

# >> type:: Dict[str, f64]

# > sema: generic annotation mismatch
# >> code
a: list[i32] = [1.0]
# <<

# >> error:: TypeError: expression `a` of type `Array[i32]` is not compatible with expression `[1.0]` of type `Array[f64]`
# >> type:: Array[i32]

# > int is python's integer, float is f64
# >> code
a: int = 1
b: float = 2
c: float = 2.5
d: i8 = a
g = int("12", 16) + a
h = float("1.5")
e: f32 = c
# <<

# >> error:: TypeError: expression `e` of type `f32` is not compatible with expression `c` of type `f64`


# > sema: annotation of a tuple
# >> code
def fun(a, b):
    (a, b): int = 1
# <<

# >> error:: SyntaxError: only single target (not tuple) can be annotated


# > sema: an annotation can be a value, evaluated like any expression (python does)
# >> code
x: (y := int) = 1
z: [t for t in (1, 2)]
def fun(a: (w := int), b: 1 < 2 < 3 = 0) -> lambda: 0:
    return y, w
# <<


# > sema: with `from __future__ import annotations`, it is its source text: no := in it
# >> code
from __future__ import annotations
x: (y := int) = 1
# <<

# >> error:: SyntaxError: named expression cannot be used within an annotation


# > sema: one name, one type: the annotation fixes the type of the name, a later value of another type is an error (`Any` opts out)
# >> code
match: int = 6
match = [1, 2, 3]
match = {"a": 1}
match = lambda x: x * 2
match = 7
# <<

# >> error:: TypeError: 'match' is int, it cannot be a Array[i32]; annotate it Any to allow both

# > sema: a name declared `Any` holds values of several types (the escape hatch of the rule)
# >> code
match: Any = 6
match = [1, 2, 3]
match[0] = "a"
match = {"a": 1}
match = lambda x: x * 2
match = 7
# <<


# > sema: an annotated container keeps its element type for the stores and the mutators (the only annotation check left for a variable)
# >> code
def fun():
    xs: list[i32] = [1]
    xs[0] = "a"
    xs.append("b")
    ys = [1]
    ys[0] = "a"
    ys.append("b")
    return xs, ys
# <<

# >> error:: TypeError: expression `xs[0]` of type `i32` is not compatible with expression `"a"` of type `str`
# >> error:: TypeError: list.append() argument 'object' must be `i32`, got `str`


# > sema: an annotation that is not a type is an unknown type, not an error (python accepts any expression)
# >> code
a: 1 = 1
b: "a" + "b" = "ab"
c: -1
d: b"x"
def fun(a: 1, b: -1) -> 2:
    return a
class K:
    x: 1 = 1
# <<

# >> call:: fun(1, 2)
# >> result:: 1
# >> type:: None

# > sema: an annotation that is not a type is not checked against the value either
# >> code
a: 1 = "s"
def fun() -> 2:
    return 1.0
# <<

# >> call:: fun()
# >> result:: 1.0
# >> type:: f64


# > sema: a `yield` in the annotation of a function body makes it a generator (an async generator for an `async def`), python's compiler sees it
# >> code
async def ag():
    x: (yield)
    return 1
# <<

# >> error:: SyntaxError: 'return' with value in async generator
# > sema: a tuple of any length: the elements are checked, the number of them is not
# >> code
def fun(t: tuple[i32, ...]) -> i32:
    a, *b = t
    return t[0] + len(b)

fun((1, 2, 3))
fun((1,))
# <<

# > sema: a tuple of any length rejects the elements it cannot hold
# >> code
def fun(t: tuple[i32, ...]) -> i32:
    return t[0] + "a"

fun((1, 2))
# <<

# >> error:: TypeError: unsupported operand type(s) for Add: 'i32' and 'str'

# > sema: the object types of builtins.pyi are types (range, generator[T], dict_keys[T], ...)
# >> code
def fun(r: range, g: generator[i32], v: dict_keys[str], c: coroutine[i32], w: dict_values[i32], x: dict_items[tuple[str, i32]]) -> i32:
    return len(r) + next(iter(g)) + len(v) + len(w) + len(x)
# <<
