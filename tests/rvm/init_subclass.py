# __init_subclass__ receives the class keywords
def trace(label, value):
    print("eval", label)
    return value


class Plugin:
    registry = []

    def __init_subclass__(cls, name=None, **kwargs):
        print("Plugin.__init_subclass__", cls.__name__, name, kwargs)
        super().__init_subclass__(**kwargs)
        cls.plugin_name = name
        Plugin.registry.append(cls)


class Csv(Plugin, name="csv"):
    pass


class Json(Plugin, name="json"):
    pass


class NoName(Plugin):
    pass


print([c.plugin_name for c in Plugin.registry])

try:
    class Bad(Plugin, name="bad", unknown=1):
        pass
except TypeError as e:
    print("TypeError", e)

try:
    class Plain(flag=True):
        pass
except TypeError as e:
    print("TypeError", e)


class Base:
    pass


try:
    class Child(Base, flag=True):
        pass
except TypeError as e:
    print("TypeError", e)

extra = {"name": "extra"}


class Extra(Plugin, **extra):
    pass


print(Extra.plugin_name)

# bases and keywords are evaluated before the body
class Ordered(trace("base", Plugin), name=trace("keyword", "ordered")):
    print("body")


# an explicit classmethod and inheritance through an intermediate class
class Counted:
    count = 0

    @classmethod
    def __init_subclass__(cls, step=1):
        Counted.count += step
        print("Counted", cls.__name__, step)


class Middle(Counted, step=2):
    pass


class Leaf(Middle, step=3):
    pass


print(Counted.count)


# the hook of the nearest parent wins, it can chain with super()
class Chained(Plugin):
    def __init_subclass__(cls, level=0, **kwargs):
        print("Chained", cls.__name__, level)
        super().__init_subclass__(**kwargs)


class Deep(Chained, level=1, name="deep"):
    pass


print(Deep.plugin_name)

# the class itself does not hear about its own creation
class Self:
    def __init_subclass__(cls):
        print("never for Self")


# the default hook
object.__init_subclass__()
try:
    Base.__init_subclass__(1)
except TypeError as e:
    print("TypeError", e)
try:
    Base.__init_subclass__(x=1)
except TypeError as e:
    print("TypeError", e)

# type() passes its keywords too
T = type("T", (Plugin,), {}, name="typed")
print(T.plugin_name)
try:
    type("U", (Base,), {}, flag=1)
except TypeError as e:
    print("TypeError", e)

# star bases
bases = (Base,)


class Starred(*bases):
    pass


print(Starred.__mro__)


# metaclass=type is the default metaclass
class WithType(Plugin, metaclass=type, name="typed2"):
    pass


print(WithType.plugin_name)

# a plain __init_subclass__ function is stored as a classmethod
print(type(Plugin.__dict__["__init_subclass__"]).__name__)
