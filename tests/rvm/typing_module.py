# the typing module: what real code imports

import typing
from typing import (TYPE_CHECKING, Any, Optional, Union, List, Dict, Tuple, Set, FrozenSet, Type,
                    Callable, Iterable, Iterator, Generator, Sequence, Mapping, MutableMapping,
                    MutableSequence, AbstractSet, Awaitable, Coroutine, AsyncIterator, Hashable,
                    Sized, Collection, Container, Reversible, DefaultDict, OrderedDict, Counter,
                    Deque, ChainMap, TypeVar, Generic, Protocol, runtime_checkable, NamedTuple,
                    TypedDict, Literal, Final, ClassVar, Annotated, cast, overload, final,
                    get_type_hints, get_origin, get_args, NewType, Self, Never, NoReturn,
                    ParamSpec, TypeVarTuple, Concatenate, TypeAlias, TypeGuard, LiteralString,
                    AnyStr, Text, SupportsInt, SupportsFloat, SupportsIndex, SupportsAbs,
                    no_type_check, assert_never, assert_type, reveal_type, is_typeddict,
                    Required, NotRequired, Unpack, IO, TextIO, BinaryIO,
                    ForwardRef, dataclass_transform, override, get_overloads, clear_overloads)
import collections
import collections.abc

if TYPE_CHECKING:
    import does_not_exist
print(TYPE_CHECKING)

# special forms and their reprs
print(Any, Optional[int], Union[int, str], Union[int, None], Union[int], Union[int, int, str])
print(List[int], Dict[str, int], Tuple[int, ...], Tuple[()], Set[int], FrozenSet[str], Type[int])
print(Callable[[int, str], bool], Callable[..., int], Callable[[], None])
print(Iterable[int], Iterator[str], Generator[int, None, None], Sequence[int], Mapping[str, int])
print(List, Dict, Callable, Tuple, Optional, Union, Literal, ClassVar, Final)
print(Literal[1, 'a', True], ClassVar[int], Final[int], Annotated[int, 'meta', 3])
print(List[List[int]], Optional[List[int]], Dict[str, Optional[int]], Union[List[int], None])
print(Never, NoReturn, Self, LiteralString, TypeAlias, AnyStr, Text)
print(DefaultDict[str, int], Deque[int], Counter[str], OrderedDict[str, int], ChainMap[str, int])
print(Awaitable[int], Coroutine[Any, Any, int], AsyncIterator[int], Hashable, Sized)
print(IO[str], TextIO, BinaryIO)

# get_origin / get_args
for tp in (List[int], Dict[str, int], Optional[int], Union[int, str], Callable[[int], str],
           Callable[..., str], Literal[1, 2], Annotated[int, 'x'], Tuple[int, ...], ClassVar[int],
           list[int], int | str, int, Generic, Final[int], Type[int]):
    print(repr(tp), get_origin(tp), get_args(tp))

# equality and hashing
print(Optional[int] == Union[int, None], Union[int, str] == Union[str, int], List[int] == List[int])
print(List[int] == list[int], hash(List[int]) == hash(List[int]), Union[int, str] == (int | str))
print(Literal[1, 2] == Literal[2, 1], Literal[1] == Literal[True])
print(len({List[int], List[int], Dict[str, int]}))

# isinstance on unsubscripted aliases
print(isinstance([], List), isinstance({}, Dict), isinstance((), Tuple), isinstance(len, Callable))
print(isinstance([], Iterable), issubclass(list, Sequence), isinstance(1, Hashable), issubclass(dict, Mapping))
try:
    isinstance([], List[int])
except TypeError as e:
    print('TypeError', e)

# TypeVar
T = TypeVar('T')
K = TypeVar('K', bound=str)
V = TypeVar('V', int, str)
T_co = TypeVar('T_co', covariant=True)
T_contra = TypeVar('T_contra', contravariant=True)
print(T, K, V, T_co, T_contra, type(T), T.__name__, K.__bound__, V.__constraints__)
print(T.__covariant__, T_co.__covariant__, T_contra.__contravariant__, T.__bound__, T.__constraints__)
print(List[T], Dict[K, V], List[T][int], Dict[K, V][str, int], Optional[T], Optional[T][int])
print(List[T].__parameters__, Dict[K, List[V]].__parameters__, Callable[[T], K].__parameters__)
print(T | None, Union[T, int][str])
P = ParamSpec('P')
Ts = TypeVarTuple('Ts')
print(P, Ts, P.args, P.kwargs, Callable[P, int], Callable[Concatenate[int, P], int])

# Generic classes
class Box(Generic[T]):
    def __init__(self, item: T) -> None:
        self.item = item
    def get(self) -> T:
        return self.item

print(Box, Box[int], Box.__parameters__, Box.__orig_bases__, Box.__mro__)
b = Box[int](3)
print(b.get(), b.__orig_class__, type(b), Box[int].__origin__, Box[int].__args__)
print(get_origin(Box[int]), get_args(Box[int]), isinstance(b, Box))

class Pair(Generic[K, V]):
    pass
print(Pair[str, int], Pair[str, V], Pair[str, V][int], Pair.__parameters__)
try:
    Pair[int]
except TypeError as e:
    print('TypeError', e)

class IntBox(Box[int]):
    pass
print(IntBox.__orig_bases__, IntBox.__mro__, IntBox.__parameters__, IntBox(1).get())

class MyList(List[T]):
    pass
print(MyList.__mro__, MyList.__parameters__, MyList[int], MyList([1, 2]))

class MyMapping(Mapping[K, V]):
    def __init__(self, d): self.d = d
    def __getitem__(self, k): return self.d[k]
    def __iter__(self): return iter(self.d)
    def __len__(self): return len(self.d)
m = MyMapping({'a': 1})
print(MyMapping.__parameters__, dict(m), m.get('b', 2), isinstance(m, collections.abc.Mapping))

class Both(Box[T], Generic[T]):
    pass
print(Both.__parameters__, Both[str])
try:
    Generic[int]
except TypeError as e:
    print('TypeError', e)
try:
    Generic()
except TypeError as e:
    print('TypeError', e)

# Protocol
@runtime_checkable
class Closable(Protocol):
    def close(self) -> None: ...

class Resource:
    def close(self) -> None:
        pass

class SizedProto(Protocol):
    def __len__(self) -> int: ...

print(isinstance(Resource(), Closable), isinstance(1, Closable), issubclass(Resource, Closable))
try:
    isinstance([], SizedProto)
except TypeError as e:
    print('TypeError', e)

class GenProto(Protocol[T]):
    def get(self) -> T: ...
print(GenProto.__parameters__, GenProto[int])
print(isinstance(3, SupportsInt), isinstance('a', SupportsInt), isinstance(3.0, SupportsFloat), isinstance(1, SupportsIndex))

class Impl(Closable):
    pass
print(Impl.__mro__[1:], isinstance(Impl(), Closable))
try:
    Closable()
except TypeError as e:
    print('TypeError', e)

# NamedTuple
class Point(NamedTuple):
    x: int
    y: int = 0
    def norm(self) -> int:
        return self.x * self.x + self.y * self.y

p = Point(3, 4)
print(p, p.norm(), Point(1), p._fields, p._field_defaults, Point.__annotations__, p._asdict())
print(isinstance(p, tuple), p._replace(x=5), Point._make([7, 8]), Point.__name__)
Emp = NamedTuple('Emp', [('name', str), ('id', int)])
print(Emp('a', 1), Emp.__annotations__)

class GenNT(NamedTuple, Generic[T]):
    value: T
print(GenNT(1), GenNT[int])

# TypedDict
class Movie(TypedDict):
    name: str
    year: int

class Movie2(Movie, total=False):
    rating: float

mv = Movie(name='Blade Runner', year=1982)
print(mv, type(mv), sorted(Movie.__required_keys__), sorted(Movie2.__required_keys__), Movie2.__optional_keys__)
print(Movie.__total__, Movie2.__total__, is_typeddict(Movie), is_typeddict(dict), sorted(get_type_hints(Movie2)))
Alt = TypedDict('Alt', {'a': int, 'b': str})
print(Alt(a=1, b='x'), Alt.__required_keys__ == {'a', 'b'})

class WithReq(TypedDict, total=False):
    a: Required[int]
    b: NotRequired[str]
    c: int
print(sorted(WithReq.__required_keys__), sorted(WithReq.__optional_keys__))
try:
    isinstance({}, Movie)
except TypeError as e:
    print('TypeError', e)

# cast, overload, final, NewType, no_type_check, assert_never
print(cast(int, 'x'), cast('List[int]', [1]), cast(List[int], 3))

@overload
def f(x: int) -> int: ...
@overload
def f(x: str) -> str: ...
def f(x):
    return x
print(f(1), f('a'), len(get_overloads(f)))
try:
    @overload
    def g(x: int) -> int: ...
    g(1)
except NotImplementedError as e:
    print('NotImplementedError', e)

@final
class Leaf:
    @final
    def m(self): pass
print(Leaf.__final__, Leaf.m.__final__)

UserId = NewType('UserId', int)
print(UserId, UserId(5), type(UserId(5)), UserId.__supertype__, UserId.__name__)
class Derived(UserId if False else int): pass

@no_type_check
def untyped(x: int) -> str: return x
print(untyped(1))
try:
    assert_never(1)
except AssertionError as e:
    print('AssertionError', e)
print(assert_type(3, int))

@override
def ov(): pass
print(ov.__override__)

@dataclass_transform()
def mk(cls): return cls
print(mk.__dataclass_transform__['eq_default'])

# get_type_hints
class Annotated1:
    a: int
    b: 'str'
    c: Optional[List[int]] = None
    d: ClassVar[int] = 3

def func(x: int, y: 'List[str]' = None) -> 'Dict[str, int]':
    pass

print(get_type_hints(Annotated1))
print(get_type_hints(func))
def func2(a: Annotated[int, 'm'], b: 'Optional[int]') -> None: pass
print(get_type_hints(func2), get_type_hints(func2, include_extras=True))

class Base1:
    x: int
class Child1(Base1):
    y: str
print(get_type_hints(Child1))

# Annotated
A = Annotated[List[int], 'doc']
print(A, A.__metadata__, A.__origin__, get_origin(A), get_args(A))
print(Annotated[Annotated[int, 1], 2])

# ForwardRef
print(ForwardRef('int'), ForwardRef('int') == ForwardRef('int'), List['int'])

# Self in a method
class Node:
    def clone(self) -> Self:
        return self
print(get_type_hints(Node.clone))

# errors
for bad in (lambda: Optional[int, str], lambda: Union[()], lambda: Literal[()] if False else ClassVar[int, str],
            lambda: Callable[int, str], lambda: Generic[T, T]):
    try:
        bad()
    except TypeError as e:
        print('TypeError', e)
try:
    class Bad(Any): pass
    print('subclass of Any', Bad.__mro__)
except TypeError as e:
    print('TypeError', e)
try:
    Union[int, str]()
except TypeError as e:
    print('TypeError', e)

print(typing.__name__, 'Optional' in typing.__all__, 'List' in dir(typing))

# the class machinery typing relies on: any expression as a base, __bases__ assignment,
# __mro_entries__ of a function
class Base2:
    def who(self): return 'Base2'
class Other: pass
class Sub(Other if len(dir()) < 0 else Base2, metaclass=type if True else None): pass
class SubSub(Sub): pass
print(Sub.__mro__, SubSub().who())
Sub.__bases__ = (Other, Base2)
print(Sub.__bases__, SubSub.__mro__)
for bad in ((), [Base2], (1,), (SubSub,)):
    try:
        Sub.__bases__ = bad
    except TypeError as e:
        print('TypeError', e)
def entries(bases): return (Base2,)
def marker(): pass
marker.__mro_entries__ = entries
class FromFunction(marker): pass
print(FromFunction.__bases__, FromFunction.__orig_bases__ == (marker,))
