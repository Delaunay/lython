# descriptors, __set_name__ and __init_subclass__
class Typed:
    def __set_name__(self, owner, name):
        self.name = "_" + name
        print("set_name", owner.__name__, name)

    def __get__(self, obj, objtype=None):
        if obj is None:
            return self
        return getattr(obj, self.name, None)

    def __set__(self, obj, value):
        if not isinstance(value, int):
            raise TypeError(self.name + " must be int")
        setattr(obj, self.name, value)


class Lazy:
    def __get__(self, obj, objtype=None):
        return "computed"


class Point:
    x = Typed()
    y = Typed()
    z = Lazy()


p = Point()
p.x = 3
print(p.x, p.y, p.z, Point.x.name)
p.z = "shadow"
print(p.z)
try:
    p.y = "bad"
except TypeError as e:
    print("TypeError", e)


class Plugin:
    registry = []

    def __init_subclass__(cls):
        Plugin.registry.append(cls.__name__)


class A(Plugin):
    pass


class B(A):
    pass


print(Plugin.registry)


class Deleter:
    def __get__(self, obj, objtype=None):
        return 1

    def __delete__(self, obj):
        print("deleted")


class H:
    d = Deleter()


h = H()
del h.d
print(h.d)
