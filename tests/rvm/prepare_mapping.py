# a metaclass __prepare__ can return any mapping: the class body names go through its
# __getitem__ / __setitem__ / __delitem__, the metaclass receives the mapping


class Recorder:
    def __init__(self):
        self.data = {}
        self.log = []

    def __getitem__(self, key):
        self.log.append(("get", key))
        return self.data[key]

    def __setitem__(self, key, value):
        self.log.append(("set", key))
        self.data[key] = value

    def __delitem__(self, key):
        self.log.append(("del", key))
        del self.data[key]


class Meta(type):
    @classmethod
    def __prepare__(mcs, name, bases, **kwargs):
        return Recorder()

    def __new__(mcs, name, bases, ns, **kwargs):
        print("namespace:", type(ns).__name__)
        print("log:", [entry for entry in ns.log if entry[1] in ("a", "b", "c", "x", "tmp", "method", "kind")])
        return super().__new__(mcs, name, bases, dict(ns.data))


x = 10


class C(metaclass=Meta):
    a = 1
    b = a + 1
    c = x
    tmp = 3
    del tmp

    def method(self):
        return __class__.__name__

    kind = type(locals()).__name__


print(C.kind, C.a, C.b, C.c, hasattr(C, "tmp"), C().method(), sorted(k for k in vars(C) if not k.startswith("__") and k != "kind"))


# a __prepare__ returning a non mapping
class Bad(type):
    @classmethod
    def __prepare__(mcs, name, bases):
        return 42


try:

    class D(metaclass=Bad):
        pass

except TypeError as e:
    print("TypeError:", e)


# type.__new__ needs a dict
class Plain(type):
    @classmethod
    def __prepare__(mcs, name, bases):
        return Recorder()


try:

    class E(metaclass=Plain):
        y = 1

except TypeError as e:
    print("TypeError:", e)


# a name missing from the mapping is looked up in the globals, then the builtins
class Lookup(type):
    @classmethod
    def __prepare__(mcs, name, bases):
        return Recorder()

    def __new__(mcs, name, bases, ns):
        return super().__new__(mcs, name, bases, dict(ns.data))


class F(metaclass=Lookup):
    z = len("abc") + x

print(F.z)
