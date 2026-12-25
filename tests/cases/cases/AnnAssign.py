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
