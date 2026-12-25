# types.GenericAlias: the substitution of the type parameters (python's _Py_subs_parameters),
# the unpacked aliases (*tuple[int]), the attributes forwarded to the origin
from typing import TypeVar, ParamSpec, TypeVarTuple, Callable
T = TypeVar("T"); U = TypeVar("U"); P = ParamSpec("P"); Ts = TypeVarTuple("Ts")
def show(f):
    try:
        print(f())
    except Exception as e:
        print(type(e).__name__, e)
show(lambda: list[T][None])
show(lambda: dict[T, U][int, str])
show(lambda: dict[T, list[U]][int, str])
show(lambda: list[[T]].__parameters__)
show(lambda: tuple[T, *Ts].__parameters__)
show(lambda: tuple[T, *Ts][int, str, bytes])
show(lambda: tuple[T, *Ts][int])
show(lambda: tuple[*Ts][()])
show(lambda: tuple[T, *Ts][int, *tuple[str, ...]])
show(lambda: tuple[int, *tuple[str]])
show(lambda: (*tuple[int],))
show(lambda: (*tuple[int],)[0].__unpacked__)
show(lambda: tuple[int].__unpacked__)
show(lambda: list[*tuple[int, str]])
show(lambda: type(next(iter(tuple[int]))))
show(lambda: next(iter(tuple[int])) == tuple[int])
show(lambda: list[int].__getitem__)
show(lambda: list[int].__getitem__ is list.__getitem__)
show(lambda: list[int].__len__)
show(lambda: list[int].__mro__)
show(lambda: list[int].__name__)
show(lambda: list[int].__qualname__)
show(lambda: list[int].__module__)
show(lambda: list[int].__doc__ == list.__doc__)
show(lambda: list[int].append)
show(lambda: dict[str, int].fromkeys("ab"))
show(lambda: list[int].__class__)
show(lambda: list[int].__dict__ if False else 1)
show(lambda: Callable[P, T][[int, str], bool])
show(lambda: Callable[P, T][..., bool])
show(lambda: list[P][int, str] )
show(lambda: list[P][[int, str]] )
show(lambda: list[T][int, str])
show(lambda: list[T, U][int])
show(lambda: list[int][int])
show(lambda: list[*Ts][int, str])
show(lambda: list[*Ts].__parameters__)
show(lambda: list[T][(int,)])
show(lambda: tuple[*Ts, T][int])
show(lambda: tuple[*Ts, T][()])
show(lambda: dict[T, list[*Ts]][int, str, bytes])
show(lambda: list[T][*tuple[int, str]])
show(lambda: list[T][*tuple[int]])
show(lambda: [*tuple[int]][0] is not None)
show(lambda: dir(list[int]) == dir(list))
show(lambda: list[int] == list[int], )
show(lambda: hash(list[int]) == hash(list[int]))
show(lambda: (*tuple[int],)[0] == tuple[int])
show(lambda: isinstance([], list[int]))
show(lambda: list[T][T])
show(lambda: list[T].__args__)
show(lambda: list[int].__unpacked__)
show(lambda: list[int].__typing_unpacked_tuple_args__)
show(lambda: (*tuple[int, str],)[0].__typing_unpacked_tuple_args__)
show(lambda: (*tuple[int, ...],)[0].__typing_unpacked_tuple_args__)
show(lambda: (*tuple[int],)[0].__typing_is_unpacked_typevartuple__)
show(lambda: list[int].__copy__)
show(lambda: list[int].__deepcopy__)
show(lambda: list[int].__reduce__())
show(lambda: list[int].__eq__)

# the substitution calls the __typing_subst__ of the parameters: an invalid arg is an error
show(lambda: list[T][1])
show(lambda: list[T]["int"])
show(lambda: dict[T, U][int, None])
show(lambda: (list[T] | None)[None])
show(lambda: (list[T] | dict[T, U])[int, str])

# P: a list of types, ... or another ParamSpec
Q = ParamSpec("Q")
show(lambda: list[P].__parameters__)
show(lambda: dict[T, P][int, [str]])
show(lambda: dict[T, P][int, Q])


# an object substituting itself like a type parameter
class Var:
    def __typing_subst__(self, arg):
        return ("substituted", arg)

    def __repr__(self):
        return "Var"


v = Var()
show(lambda: list[v].__parameters__)
show(lambda: list[v][int])

# generic classes and type aliases
class Box[T]:
    pass

type Pair[A, B] = tuple[A, B]
show(lambda: list[Box[T]][int])
show(lambda: list[Pair[T, int]][str])
show(lambda: Pair[*tuple[int, str]])

class Many[*Ts]:
    pass

show(lambda: list[Many[*Ts]][int, str])
show(lambda: tuple[*Ts][int, str].__args__)

# unpacked aliases
star = next(iter(tuple[int, str]))
print(star, star.__unpacked__, star.__origin__, star.__args__, star.__parameters__, star == tuple[int, str])
print(star == next(iter(tuple[int, str])), hash(star) == hash(tuple[int, str]), list(iter(list[T]))[0])
print(next(iter(list[T]))[int], next(iter(list[T]))[int].__unpacked__, star.__reduce__()[0].__name__)
