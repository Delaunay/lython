# the abc module: ABCMeta, ABC, abstractmethod
import abc
from abc import ABC, ABCMeta, abstractmethod


class Shape(ABC):
    @abstractmethod
    def area(self):
        ...

    @abstractmethod
    def perimeter(self):
        ...

    def describe(self):
        return type(self).__name__ + " of area " + str(self.area())


print(type(Shape) is ABCMeta, sorted(Shape.__abstractmethods__), type(Shape.__abstractmethods__).__name__)
try:
    Shape()
except TypeError as e:
    print("TypeError", e)


class Half(Shape):
    def area(self):
        return 1


try:
    Half()
except TypeError as e:
    print("TypeError", e)


class Square(Half):
    def __init__(self, side):
        self.side = side

    def area(self):
        return self.side ** 2

    def perimeter(self):
        return 4 * self.side


sq = Square(3)
print(sq.describe(), sq.perimeter(), Square.__abstractmethods__)
print(isinstance(sq, Shape), issubclass(Square, Shape), isinstance(1, Shape))


# metaclass=ABCMeta, abstract properties, classmethods and staticmethods
class Base(metaclass=ABCMeta):
    @property
    @abstractmethod
    def name(self):
        ...

    @classmethod
    @abstractmethod
    def make(cls):
        ...

    @staticmethod
    @abstractmethod
    def helper():
        ...


print(sorted(Base.__abstractmethods__))


class Impl(Base):
    @property
    def name(self):
        return "impl"

    @classmethod
    def make(cls):
        return cls()

    @staticmethod
    def helper():
        return "help"


print(Impl.make().name, Impl.helper())


# virtual subclasses
class Drawable(ABC):
    pass


class Circle:
    pass


print(issubclass(Circle, Drawable), isinstance(Circle(), Drawable))
Drawable.register(Circle)
print(issubclass(Circle, Drawable), isinstance(Circle(), Drawable))


@Drawable.register
class Text:
    pass


print(Text.__name__, issubclass(Text, Drawable), Drawable.register(Text) is Text)
try:
    Drawable.register(1)
except TypeError as e:
    print("TypeError", e)


class Sub(Drawable):
    pass


class Registered:
    pass


Sub.register(Registered)
print(issubclass(Registered, Sub), issubclass(Registered, Drawable))


# __subclasshook__
class Sized(ABC):
    @classmethod
    def __subclasshook__(cls, C):
        if cls is Sized:
            return any("__len__" in B.__dict__ for B in C.__mro__)
        return NotImplemented


print(issubclass(list, Sized), issubclass(int, Sized), isinstance("abc", Sized), isinstance(3, Sized))


# update_abstractmethods
class Late(ABC):
    def f(self):
        pass


Late.f = abstractmethod(lambda self: None)
abc.update_abstractmethods(Late)
print(sorted(Late.__abstractmethods__))
try:
    Late()
except TypeError as e:
    print("TypeError", e)
Late.__abstractmethods__ = frozenset()
print(type(Late()).__name__)

print(abc.get_cache_token() >= 0, ABC.__slots__, ABC.__module__, repr(ABCMeta))
