# types.GenericAlias: list[int], dict[str, int], ... (PEP 585)
import types


def show(fn):
    try:
        print(repr(fn()))
    except Exception as err:
        print(type(err).__name__, err)


print(list[int], dict[str, int], tuple[int, ...], tuple[()], set[bytes], frozenset[str], type[int])
print(enumerate[int], list[list[int]], dict[str, list[int]], tuple[int], list[int, str])
print(type(list[int]), type(list[int]).__name__, type(list[int]).__module__, types.GenericAlias)
print(list[int].__origin__, list[int].__args__, list[int].__parameters__)
# a trailing comma or a tuple: the arguments are the elements of the tuple
print(list[int,], list[(int,)], dict[str, int,], list[(int,)].__args__, list[int,] == list[int])
print(dict[str, int].__args__, tuple[int, ...].__args__, tuple[()].__args__)
print(str(list[int]), f"{dict[str, int]}", repr(list[[int, str]]))


class C:
    pass


def f():
    pass


print(list[C], list[f, len, ...], list[1, "a"], list[None], list[type(None)])

# equality and hash
print(list[int] == list[int], list[int] == list[str], list[int] == list, list[int] != list[int])
print(hash(list[int]) == hash(list[int]), dict[str, int] == dict[str, int])
print({list[int]: 1}[list[int]])

# the other attributes are the origin's
print(list[int].__name__, list[int].__qualname__, list[int].__module__, list[int].__class__)
print(list[int].append is list.append, tuple[int].count is tuple.count)
show(lambda: list[int].foo)
show(lambda: setattr(list[int], "foo", 1))
show(lambda: setattr(list[int], "__origin__", list))

# calling it constructs the origin
print(list[int]([1, 2]), dict[str, int](a=1), list[int](), tuple[int, ...]("ab"), set[int]())
print(callable(list[int]), type(list[int]([1])))

# isinstance / issubclass reject it
show(lambda: isinstance([], list[int]))
show(lambda: issubclass(list, list[int]))
show(lambda: isinstance([], (str, list[int])))
print(isinstance([], (list, list[int])))
show(lambda: isinstance(1, 3))
show(lambda: issubclass(int, 3))
show(lambda: issubclass(3, int))

# not generic
show(lambda: list[int][int])
show(lambda: int[int])
show(lambda: C[int])
show(lambda: C()[int])
show(lambda: types.GenericAlias(list, int))
show(lambda: types.GenericAlias(list, (int, str)))
show(lambda: list.__class_getitem__(int))
show(lambda: dict.__class_getitem__((str, int)))


# subclassing a generic alias: __mro_entries__, __orig_bases__
class L(list[int]):
    pass


print(L.__orig_bases__, L.__bases__, L.__mro__, L[str], L([1, 2]))
print(list[int].__mro_entries__((list[int],)))
print("__orig_bases__" in C.__dict__)


# __class_getitem__ of user classes: an implicit classmethod
class Box:
    def __class_getitem__(cls, item):
        return (cls.__name__, item)


print(Box[int], Box[int, str], type(Box.__dict__["__class_getitem__"]).__name__)


class SubBox(Box):
    pass


print(SubBox[bytes])


class Generic:
    def __class_getitem__(cls, item):
        return types.GenericAlias(cls, item)


print(Generic[int], Generic[int].__origin__ is Generic, type(Generic[int]()))
show(lambda: Generic[int]().__orig_class__)


class Explicit:
    @classmethod
    def __class_getitem__(cls, item):
        return cls, item


print(Explicit[1])

# type parameters (PEP 695)
type Alias[T, U] = dict[T, U]
T, U = Alias.__type_params__
print(list[T], list[T].__parameters__, dict[T, U].__parameters__, list[list[T]].__parameters__)
print(dict[T, T].__parameters__, dict[U, list[T]].__parameters__)
print(list[T][int], dict[T, U][int, str], dict[T, list[U]][int, str], dict[T, T][int])
print(tuple[T, ...][int], list[T][list[U]], list[T][list[U]].__parameters__)
show(lambda: list[T][int, str])
show(lambda: dict[T, U][int])
show(lambda: tuple[int, ...][int])

# generic type aliases are subscriptable
print(Alias[int, str], Alias[int, str].__origin__ is Alias, Alias[int, str].__args__)
type Plain = int
show(lambda: Plain[int])
print(Alias.__value__, Alias.__value__.__origin__)
