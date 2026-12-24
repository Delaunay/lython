# metaclasses: class M(type), class C(metaclass=M)
def trace(label, value):
    print("eval", label)
    return value


class Meta(type):
    def __new__(mcs, name, bases, ns, **kwargs):
        print("Meta.__new__", mcs.__name__, name, [b.__name__ for b in bases], sorted(k for k in ns if not k.startswith("__")), kwargs)
        cls = super().__new__(mcs, name, bases, ns)
        cls.created_by = mcs.__name__
        return cls

    def __init__(cls, name, bases, ns, **kwargs):
        print("Meta.__init__", name, kwargs)
        super().__init__(name, bases, ns)

    def describe(cls):
        return "class " + cls.__name__

    @property
    def upper_name(cls):
        return cls.__name__.upper()

    meta_attr = "from meta"


class A(metaclass=Meta):
    x = 1

    def method(self):
        return "A.method"


print(type(A) is Meta, type(A).__name__, A.__class__ is Meta)
print(isinstance(A, Meta), isinstance(A, type), issubclass(Meta, type))
print(A.created_by, A.describe(), A.upper_name, A.meta_attr)
print(A().method(), A.x)

# the metaclass attributes are not visible on the instances
a = A()
for name in ("describe", "upper_name", "meta_attr"):
    try:
        getattr(a, name)
    except AttributeError as e:
        print("AttributeError", e)
print(hasattr(A, "describe"), hasattr(a, "describe"))


# inherited metaclass
class B(A, flag=1):
    def __init_subclass__(cls, **kw):
        print("B.__init_subclass__", cls.__name__, kw)


print(type(B) is Meta, B.created_by)


class C(B):
    pass


print(type(C).__name__)

# the class attributes win over the (non data) metaclass attributes
class D(metaclass=Meta):
    meta_attr = "from class"
    describe = "shadowed"


print(D.meta_attr, D.describe, D.upper_name)


# a derived metaclass
class SubMeta(Meta):
    pass


class E(A, metaclass=SubMeta):
    pass


print(type(E).__name__, E.created_by)


# most derived metaclass: SubMeta wins over the explicit Meta
class F(E, metaclass=Meta):
    pass


print(type(F).__name__)


# metaclass conflict
class Other(type):
    pass


class G(metaclass=Other):
    pass


try:
    class H(A, G):
        pass
except TypeError as e:
    print("TypeError", e)

try:
    class I(A, metaclass=Other):
        pass
except TypeError as e:
    print("TypeError", e)


# __call__ on the metaclass controls the instantiation: singletons
class Singleton(type):
    instances = {}

    def __call__(cls, *args, **kwargs):
        if cls not in Singleton.instances:
            print("creating", cls.__name__, args, kwargs)
            Singleton.instances[cls] = super().__call__(*args, **kwargs)
        return Singleton.instances[cls]


class Config(metaclass=Singleton):
    def __init__(self, value, flag=False):
        self.value = value
        self.flag = flag


c1 = Config(1, flag=True)
c2 = Config(2)
print(c1 is c2, c1.value, c1.flag, type(c1).__name__)


# __call__ returning something else
class Factory(type):
    def __call__(cls, *args):
        return ("made", cls.__name__, args)


class Product(metaclass=Factory):
    pass


print(Product(1, 2))


# __prepare__: the namespace of the class body
class OrderedMeta(type):
    @classmethod
    def __prepare__(mcs, name, bases, **kwargs):
        print("__prepare__", mcs.__name__, name, bases, kwargs)
        return {"injected": 42}

    def __new__(mcs, name, bases, ns, **kwargs):
        print("ns keys", [k for k in ns])
        return super().__new__(mcs, name, bases, ns)

    def __init__(cls, name, bases, ns, **kwargs):
        super().__init__(name, bases, ns)


class Ordered(metaclass=OrderedMeta, option=trace("option", 1)):
    print("body sees", injected)
    b = 2
    a = 1


print(Ordered.injected)


# a dict subclass as the namespace: its __setitem__ sees the assignments
class RecordingDict(dict):
    def __setitem__(self, key, value):
        if not key.startswith("__"):
            print("set", key, value)
        super().__setitem__(key, value)

    def __getitem__(self, key):
        if key == "magic":
            return "magic value"
        return super().__getitem__(key)


class RecordingMeta(type):
    def __prepare__(name, bases):
        return RecordingDict()

    def __new__(mcs, name, bases, ns):
        print("ns type", type(ns).__name__)
        return super().__new__(mcs, name, bases, dict(ns))


class Recorded(metaclass=RecordingMeta):
    x = 1
    y = x + 1
    print("magic:", magic)
    del x


print(Recorded.y, hasattr(Recorded, "x"))


# duplicate detection with __prepare__
class NoDupDict(dict):
    def __setitem__(self, key, value):
        if key in self:
            raise TypeError("duplicate " + key)
        super().__setitem__(key, value)


class NoDup(type):
    @classmethod
    def __prepare__(mcs, name, bases):
        return NoDupDict()


try:
    class Dup(metaclass=NoDup):
        def f(self):
            pass

        def f(self):
            pass
except TypeError as e:
    print("TypeError", e)

try:
    class BadPrepare(type):
        @classmethod
        def __prepare__(mcs, name, bases):
            return 1

    class X(metaclass=BadPrepare):
        pass
except TypeError as e:
    print("TypeError", e)


# keywords go to __prepare__, __new__, __init__ and __init_subclass__
class KwMeta(type):
    @classmethod
    def __prepare__(mcs, name, bases, **kw):
        print("prepare kw", kw)
        return {}

    def __new__(mcs, name, bases, ns, **kw):
        print("new kw", kw)
        return super().__new__(mcs, name, bases, ns, **kw)

    def __init__(cls, name, bases, ns, **kw):
        print("init kw", kw)
        super().__init__(name, bases, ns, **kw)


class KwBase(metaclass=KwMeta):
    def __init_subclass__(cls, **kw):
        print("init_subclass kw", cls.__name__, kw)


class KwChild(KwBase, color="red"):
    pass


# a function as the metaclass
def make_class(name, bases, ns, **kw):
    print("make_class", name, bases, sorted(k for k in ns if not k.startswith("__")), kw)
    return 42


class NotAClass(metaclass=make_class, extra=1):
    y = 1


print(NotAClass)


# type(name, bases, ns) uses the metaclass of the bases
Dyn = type("Dyn", (A,), {"z": 3})
print(type(Dyn).__name__, Dyn.z, Dyn.created_by)
Dyn2 = Meta("Dyn2", (), {"w": 4})
print(type(Dyn2).__name__, Dyn2.w)
Dyn3 = type("Dyn3", (), {})
print(type(Dyn3) is type)


# __class__ cell and super() in the methods of the metaclass
class CellMeta(type):
    def __new__(mcs, name, bases, ns):
        print("CellMeta", __class__.__name__)
        return super().__new__(mcs, name, bases, ns)

    def info(cls):
        return super().mro()[0].__name__


class WithCell(metaclass=CellMeta):
    def m(self):
        return __class__


print(WithCell().m() is WithCell, WithCell.info())


# the class keeps the __class__ cell of its body when the metaclass rebuilds the namespace
class Rebuild(type):
    def __new__(mcs, name, bases, ns):
        return super().__new__(mcs, name, bases, {k: v for k, v in ns.items()})


class UsesSuper(metaclass=Rebuild):
    def m(self):
        return super().__init__() is None


print(UsesSuper().m())


# a metaclass dropping __classcell__
class Drop(type):
    def __new__(mcs, name, bases, ns):
        ns = {k: v for k, v in ns.items() if k != "__classcell__"}
        return super().__new__(mcs, name, bases, ns)


try:
    class Dropped(metaclass=Drop):
        def m(self):
            return __class__
except RuntimeError as e:
    print("RuntimeError", e)


# __instancecheck__ and __subclasscheck__
class Duck(type):
    def __instancecheck__(cls, obj):
        return hasattr(obj, "quack")

    def __subclasscheck__(cls, sub):
        return hasattr(sub, "quack")


class Quacker(metaclass=Duck):
    pass


class Mallard:
    def quack(self):
        pass


print(isinstance(Mallard(), Quacker), isinstance(1, Quacker), isinstance(Quacker(), Quacker))
print(issubclass(Mallard, Quacker), issubclass(int, Quacker), issubclass(Mallard, (int, Quacker)))
print(isinstance(Mallard(), (int, Quacker)))


# dunder methods of the metaclass apply to the class
class Container(type):
    def __len__(cls):
        return 3

    def __iter__(cls):
        return iter([1, 2, 3])

    def __getitem__(cls, item):
        return ("item", item)

    def __repr__(cls):
        return "<Container " + cls.__name__ + ">"

    def __contains__(cls, item):
        return item == 2

    def __or__(cls, other):
        return "or"

    def __bool__(cls):
        return False


class Box(metaclass=Container):
    pass


print(len(Box), list(Box), Box[0], repr(Box), str(Box), 2 in Box, Box | int, bool(Box))
print([Box], Box.__name__)


# metaclass with setattr through a property
class Counted(type):
    @property
    def count(cls):
        return cls._count

    @count.setter
    def count(cls, value):
        print("set count", value)
        cls._count = value


class Counter(metaclass=Counted):
    _count = 0


Counter.count = 5
print(Counter.count, Counter._count)


# metaclass __getattr__
class Fallback(type):
    def __getattr__(cls, name):
        return "missing " + name


class Lazy(metaclass=Fallback):
    present = 1


print(Lazy.present, Lazy.absent)


# registering subclasses in the metaclass
class Registry(type):
    classes = []

    def __init__(cls, name, bases, ns):
        super().__init__(name, bases, ns)
        if bases:
            Registry.classes.append(name)


class Root(metaclass=Registry):
    pass


class Leaf1(Root):
    pass


class Leaf2(Leaf1):
    pass


print(Registry.classes)


# __mro_entries__ runs before the class body
class Entry:
    def __mro_entries__(self, bases):
        print("mro_entries", len(bases))
        return (A,)


class FromEntry(Entry()):
    print("body")


print(type(FromEntry).__name__, FromEntry.__orig_bases__[0].__class__.__name__, FromEntry.__bases__[0].__name__)

# type.__new__ checks its arguments
for args in [("X",), ("X", (), {}, 1), (1, (), {}), ("X", 1, {}), ("X", (), 1)]:
    try:
        type.__new__(Meta, *args)
    except TypeError as e:
        print("TypeError", e)
try:
    type.__new__(int, "X", (), {})
except TypeError as e:
    print("TypeError", e)

# methods of type on a class with a metaclass
print(A.mro() == [A, object], Meta.__mro__ == (Meta, type, object), type.__call__(Config, 1) is c1)
print(sorted(k for k in Meta.__dict__ if not k.startswith("__")))
print(Meta.__prepare__("x", ()))
