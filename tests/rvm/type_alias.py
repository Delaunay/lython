# The type statement (PEP 695): `type` is a soft keyword


def show_error(fn):
    try:
        print("no error", fn())
    except Exception as err:
        print(type(err).__name__, err)


type Number = int  # a trailing comment
print(Number, type(Number), Number.__name__, Number.__value__, Number.__type_params__, Number.__module__)
print(type(Number).__name__, type(Number).__module__, repr(Number), str(Number), f"{Number}")
print(Number is Number, Number == Number, Number.__value__ is int, isinstance(3, Number.__value__))

# the value is evaluated lazily, on first use, and only once
evaluated = []


def trace(value):
    evaluated.append(value)
    return value


type Later = trace(Point)
print(evaluated)


class Point:
    pass


print(Later.__value__ is Point, evaluated)
print(Later.__value__ is Point, evaluated)

# errors are raised by __value__, not by the statement
type Missing = undefined_name
print(Missing.__name__)
show_error(lambda: Missing.__value__)

# a type alias can reference itself
type Nested = tuple[int, Nested]
print(Nested.__name__, Nested.__value__.__name__)

# generic type aliases
type Pair[T] = tuple[T, T]
type Mapping[K, V: int, *Ts, **P] = dict[K, V]
print(Pair.__type_params__, Mapping.__type_params__)
print([p.__name__ for p in Mapping.__type_params__])
print([type(p).__name__ for p in Mapping.__type_params__], type(Pair.__type_params__[0]))
type Bounded[T: (int, str), U: float,] = list[T]
print(Bounded.__type_params__, Bounded.__value__.__name__)

# the type parameters shadow the outer names in the value only
T = "outer"
type Shadow[T] = T
print(Shadow.__value__, type(Shadow.__value__).__name__, T)

# in functions and classes
def make():
    type Local = str
    return Local


alias = make()
print(alias, alias.__value__, make() is make())


class Box:
    type Content = bytes

    def get(self):
        return self.Content


print(Box.Content, Box.Content.__value__, Box().get() is Box.Content)

# rebinding: type aliases are regular names
type Number = float
print(Number.__value__)
Number = 1
print(Number)

# `type` keeps working as a name
print(type(1), type("a").__name__, type.__name__)
x = type
print(x(2.5))
type = 3
print(type)
type += 1
print(type)
type, other = 1, 2
print(type, other)
del type
print(type(None))
print([type for type in range(3)])


def f(type=int):
    return type


print(f(), f(type=str))


class Obj:
    type = "attr"


print(Obj.type, Obj().type)
d = {"type": 1}
print(d["type"])

# read only attributes
show_error(lambda: setattr(Pair, "__name__", "Other"))
show_error(lambda: setattr(Pair, "__value__", 1))
show_error(lambda: setattr(Pair, "__type_params__", ()))
show_error(lambda: delattr(Pair, "__name__"))
show_error(lambda: setattr(Pair.__type_params__[0], "__name__", "U"))
print(Pair.__name__, Pair.__type_params__)

# the name of a class is not shadowed by its namespace (type's data descriptors)
class Named:
    __name__ = "namespace"
    __qualname__ = "Q"


print(Named.__name__, Named().__name__, Named.__qualname__)
