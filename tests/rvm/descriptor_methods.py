# property / classmethod / staticmethod / slots expose __get__ / __set__ / __delete__,
# reversed() and the special methods of mixins after a builtin base


class C:
    __slots__ = ("slot", "_v")

    def __init__(self):
        self._v = 1

    @property
    def v(self):
        return self._v

    @v.setter
    def v(self, value):
        self._v = value

    @v.deleter
    def v(self):
        self._v = None

    @classmethod
    def make(cls):
        return cls.__name__

    @staticmethod
    def helper(x):
        return x * 2


c = C()
prop = C.__dict__["v"]
print(prop.__get__(c), prop.__get__(None, C) is prop, hasattr(prop, "__set__"), hasattr(prop, "__delete__"))
prop.__set__(c, 5)
print(c.v)
prop.__delete__(c)
print(c.v, type(prop).__get__(prop, c))
print(C.__dict__["make"].__get__(None, C)(), C.__dict__["make"].__get__(c)(), C.__dict__["helper"].__get__(c)(4))
slot = C.__dict__["slot"]
slot.__set__(c, "s")
print(slot.__get__(c), c.slot, slot.__get__(None, C) is slot)
slot.__delete__(c)
print(hasattr(c, "slot"))
try:
    property().__set__(c, 1)
except AttributeError as e:
    print("AttributeError:", e)
print([hasattr(x, "__get__") for x in (prop, classmethod(len), staticmethod(len), len, lambda: 0, 1)])


class Meta(type):
    def __iter__(cls):
        return iter([1, 2, 3])

    def __reversed__(cls):
        return iter(["r", "e", "v"])

    def __len__(cls):
        return 3


class WithMeta(metaclass=Meta):
    pass


print(list(WithMeta), list(reversed(WithMeta)), len(WithMeta))


class Rev(list):
    def __reversed__(self):
        return iter(["custom"])


print(list(reversed(Rev([1, 2]))))


class Mixin:
    def __contains__(self, item):
        return item == "magic"

    def __len__(self):
        return 42


class IntWithMixin(int, Mixin):
    pass


x = IntWithMixin(7)
print("magic" in x, 1 in x, len(x), x + 1, x == 7)
print(None.__doc__)
