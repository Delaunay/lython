# types.UnionType: int | None (PEP 604)
import types


def show(fn):
    try:
        print(repr(fn()))
    except Exception as err:
        print(type(err).__name__, err)


class C:
    pass


print(int | None, None | int, int | str, int | str | bytes, C | None, list[int] | None)
print(type(int | None), type(int | None).__name__, type(int | None).__module__, types.UnionType)
print((int | None).__args__, (int | str).__args__, (int | str).__parameters__)
print(str(int | None), f"{int | str}", (int | list[int]).__args__)

# flattened, without duplicates
print(int | int, type(int | int), int | (str | int), (int | str) | (str | bytes), type(None) | None)
print(list[int] | list[int], list[int] | list[str], int | str | int | None)
show(lambda: None | None)
show(lambda: int | 1)
show(lambda: 1 | int)
show(lambda: int | "str")
show(lambda: int | C())


def f():
    pass


show(lambda: int | f)

# equality and hash do not depend on the order
print((int | str) == (str | int), (int | str) == (int | bytes), (int | str) == int, (int | str) != (str | int))
print(hash(int | str) == hash(str | int), (int | list[int]) == (list[int] | int), {int | str: 1}[str | int])

# isinstance / issubclass check the members in order
print(isinstance(1, int | str), isinstance("a", int | str), isinstance(1.5, int | str), isinstance(None, int | None))
print(issubclass(bool, int | None), issubclass(float, int | str), isinstance(1, (str, int | None)))
print(isinstance(1, int | list[int]))
show(lambda: isinstance([], int | list[int]))
show(lambda: isinstance(1, list[int] | int))
show(lambda: issubclass(list, list[int] | int))
show(lambda: setattr(int | str, "__args__", ()))
show(lambda: setattr(int | str, "foo", 1))
show(lambda: (int | str).__name__)
show(lambda: types.UnionType())
show(lambda: (int | str)[int])


# user operators are tried first
class Meta:
    def __ror__(self, other):
        return "ror", other

    def __or__(self, other):
        return "or", other


print(int | Meta(), Meta() | int)

# with type parameters (PEP 695): a typing.Union
type Alias[T, U] = dict[T, U]
T, U = Alias.__type_params__
print(T | None, None | T, T | int, int | T, T | int | str, T | list[int], (int | str) | T, T | (int | str))
print(T | int | None, T | T, type(T | int).__name__, type(T | int).__module__)
print((T | int).__args__, (T | int).__parameters__, (T | int) == (int | T), (T | U).__parameters__)
print((list[T] | int).__parameters__, (list[T] | int)[str], (T | None)[int], list[T | None][int])
print((T | U)[int, str], (T | U)[int, int], hash(T | int) == hash(int | T))
show(lambda: isinstance(1, T | int))
print(isinstance(1, int | T))

# type aliases
type Number = int | float
print(Number.__value__, Number.__value__.__args__, Number | None, None | Number, type(Number | None).__name__)
print((Number | None).__args__)
show(lambda: isinstance(1, Number | None))
show(lambda: setattr(Number, "foo", 1))
show(lambda: setattr(T, "foo", 1))


# annotations
def g(a: int | None = None, b: list[int] | dict[str, int] = ()) -> tuple[int, ...] | None:
    return a


print(g.__annotations__)


class Annotated:
    x: list[int]
    y: dict[str, list[int]] | None = None


print(Annotated.__annotations__)
