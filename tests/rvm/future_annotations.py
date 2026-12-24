# from __future__ import annotations (PEP 563): the annotations are stored as strings, never
# evaluated
from __future__ import annotations

import __future__
import typing
from typing import List, Optional, Dict, ClassVar
import dataclasses

print(__future__.annotations)
print(__future__.annotations.getOptionalRelease(), __future__.annotations.getMandatoryRelease())
print(__future__.all_feature_names)
print(__future__.CO_FUTURE_ANNOTATIONS == __future__.annotations.compiler_flag)
print(annotations is __future__.annotations)


# the parameters and the return of a function
def f(a: int, b: List[int] = None, *args: str, c: Optional[Dict[str, int]] = None, **kw: "x") -> list[int] | None:
    pass


print(f.__annotations__)


# names that do not exist are never evaluated
def g(q: 1.5, r: None, s: True, t: b'x', u: {1: 2}, v: {1, 2}, w: [1, 2], ww: (1,), www: (),
      x: Undefined.attr[0](1, k=2), y: 'it\'s', z: "a\nb") -> f(*a, **k):
    pass


print(g.__annotations__)


# a class body: the annotations are strings, the values are evaluated
class C:
    x: int
    y: Undefined[1, 2] = 3
    z: lambda x: x + 1
    w: tuple[int, ...]
    v: a.b.c(1, k=2)[0]
    u: -1 + 2 * 3
    t: "quoted"
    s: not a and b or c
    r: x if y else z
    p: [i for i in range(3)]

    def method(self, other: C) -> C:
        return self


print(C.__annotations__)
print(C.y)
print(C.method.__annotations__)

# the module
x: Callable[[int, str], None]
y: int = 5
print(__annotations__)
print(y)


# nested functions and classes
def outer():
    def inner(a: Local) -> Other:
        pass

    class K:
        attr: Inner[int]

    local: NeverEvaluated = 1
    return inner.__annotations__, K.__annotations__


print(outer())

# typing.get_type_hints evaluates the strings
class Point:
    x: int
    y: Optional[str]


print(typing.get_type_hints(Point))


def h(a: int, b: List[int]) -> Dict[str, int]:
    pass


print(typing.get_type_hints(h))


# dataclasses read the strings (ClassVar is recognized)
@dataclasses.dataclass
class D:
    a: int
    b: List[str] = dataclasses.field(default_factory=list)
    c: ClassVar[int] = 3


print(D(1), D.c, [fl.name for fl in dataclasses.fields(D)], [fl.type for fl in dataclasses.fields(D)])

# the future imports are checked by the compiler
for source in ["from __future__ import braces", "from __future__ import nonexistent",
               "from __future__ import annotations, division\nx: undefined = 1\nprint(__annotations__)"]:
    try:
        exec(compile(source, "<test>", "exec"), {})
    except SyntaxError as e:
        print("SyntaxError", e.msg)
