# The methods of object: __repr__, __str__, comparisons, __format__, the attribute hooks
# (__getattribute__, __setattr__, __delattr__), __dir__, __reduce_ex__, __class__ assignment


def attempt(label, f):
    try:
        print(label, f())
    except (AttributeError, TypeError) as e:
        print(label, type(e).__name__, e)


class Plain:
    pass


p = Plain()
print(object.__repr__(p) == repr(p), object.__str__(p) == repr(p), str(p) == repr(p))
print(repr(p).startswith("<__main__.Plain object at 0x"))
print(object.__eq__(p, p), object.__eq__(p, 1), object.__ne__(p, p), object.__ne__(p, 1))
print(object.__lt__(p, p), p.__le__(p), p.__gt__(1), p.__ge__(p))
print(p.__eq__(p), p.__ne__(Plain()), p == p, p != Plain())
print(object.__subclasshook__(), Plain.__subclasshook__(int))
print(object.__repr__, object.__eq__, object.__getattribute__, object.__setattr__)
print(object.__format__, object.__dir__, object.__sizeof__, object.__reduce_ex__)
print(Plain.__repr__ is object.__repr__, type(p.__sizeof__()))

# format(): only the empty specification
print(format(p, "") == str(p), p.__format__("") == str(p))
attempt("format", lambda: format(p, "x"))
attempt("format list", lambda: format([1], ">5"))
attempt("format None", lambda: format(None, "s"))
attempt("format arg", lambda: object.__format__(p, 1))
print(f"{p!r:.3}", format(12, "x"), (5).__format__("03"), "ab".__format__(">4"))

# descriptor errors
attempt("no self", lambda: object.__repr__())
attempt("eq no self", lambda: object.__eq__())
attempt("name", lambda: object.__getattribute__(p, 1))
attempt("setattr name", lambda: object.__setattr__(p, 1, 2))
attempt("missing", lambda: object.__getattribute__(p, "zz"))
attempt("type", lambda: object.__setattr__(Plain, "x", 1))
attempt("type del", lambda: object.__delattr__(Plain, "x"))
attempt("del missing", lambda: object.__delattr__(p, "q"))
attempt("int", lambda: object.__setattr__(1, "x", 2))
attempt("type setattr", lambda: type.__setattr__(p, "x", 1))
print(object.__getattribute__(1, "real"), type.__repr__(Plain))


# __setattr__ / __getattribute__ / __delattr__ overrides
class Traced:
    def __init__(self):
        self.x = 1

    def __setattr__(self, name, value):
        print("set", name, value)
        super().__setattr__(name, value * 10)

    def __getattribute__(self, name):
        if name.startswith("secret"):
            raise AttributeError("hidden " + name)
        print("get", name)
        return object.__getattribute__(self, name)

    def __delattr__(self, name):
        print("del", name)
        object.__delattr__(self, name)

    def __getattr__(self, name):
        return "fallback " + name

    def method(self):
        return "method"


t = Traced()
print(t.x)
t.y = 2
print(t.y, getattr(t, "y"), hasattr(t, "y"))
setattr(t, "z", 3)
print(t.z)
print(t.secret_code)
print(t.missing)
print(t.method())
del t.y
print(vars(t) == {"x": 10, "z": 30})
attempt("deleted", lambda: object.__getattribute__(t, "y"))


# inherited by the subclasses; super().__getattribute__
class Child(Traced):
    def __getattribute__(self, name):
        if name == "magic":
            return 42
        return super().__getattribute__(name)


c = Child()
print(c.magic, c.x)


# __getattribute__ without __getattr__: the AttributeError propagates
class Strict:
    def __getattribute__(self, name):
        if name == "a":
            return "a"
        return object.__getattribute__(self, name)


s = Strict()
print(s.a, getattr(s, "b", "default"), hasattr(s, "b"))
attempt("strict", lambda: s.b)


# a hook added to the class later, removed again
class Late:
    pass


class LateChild(Late):
    pass


lc = LateChild()
lc.v = 1


def late_get(self, name):
    return "late " + name


Late.__getattribute__ = late_get
print(lc.v, lc.anything)
del Late.__getattribute__
print(lc.v)


# immutable record
class Frozen:
    __slots__ = ("a",)

    def __init__(self, a):
        object.__setattr__(self, "a", a)

    def __setattr__(self, name, value):
        raise AttributeError("frozen")


f = Frozen(3)
print(f.a)
attempt("frozen", lambda: setattr(f, "a", 4))


# __repr__ / __str__ / __eq__ calling the ones of object
class Point:
    def __init__(self, x):
        self.x = x

    def __repr__(self):
        return "Point" + super().__repr__()[len("<__main__.Point"):][:7]

    def __eq__(self, other):
        if isinstance(other, Point):
            return self.x == other.x
        return super().__eq__(other)

    __hash__ = object.__hash__


pt = Point(1)
print(repr(pt), str(pt), object.__str__(pt))
print(pt == Point(1), pt != Point(1), pt == 1, pt.__eq__(1), pt.__ne__(Point(2)))


# a metaclass using type's methods
class Meta(type):
    def __repr__(cls):
        return "Meta:" + super().__repr__()

    def __setattr__(cls, name, value):
        print("meta set", name)
        super().__setattr__(name, value)


class WithMeta(metaclass=Meta):
    pass


print(repr(WithMeta))
WithMeta.attr = 1
print(WithMeta.attr)


# the builtin types
class S(str):
    def __repr__(self):
        return "S" + super().__repr__()


print(repr(S("a")), [1].__eq__([1]), (1).__lt__(2), (1).__lt__("a"), "a".__ne__("b"))
print("x".__str__(), (3).__repr__(), [1, 2].__repr__(), S("b").__str__())


# exceptions: BaseException.__str__ / __repr__
class E(Exception):
    def __repr__(self):
        return "E!"

    def __str__(self):
        return "<" + super().__str__() + ">"


print(str(E(1)), repr(E(1)), BaseException.__str__(E(2, 3)), BaseException.__repr__(E(2)))
print(object.__repr__(E(1)).startswith("<__main__.E object at"), str(KeyError("k")), repr(ValueError()))


class R(Exception):
    def __repr__(self):
        return "R!"


print(str(R("only str")))

# __dir__
print(type(p.__dir__()).__name__, sorted(p.__dir__()) == dir(p), "__eq__" in dir(p))


class Dir:
    def __dir__(self):
        return ["b", "a"] + [n for n in super().__dir__() if n == "own"]

    def own(self):
        pass


print(dir(Dir()))

# __reduce_ex__
p.attr = 1
r = p.__reduce_ex__(2)
print(r[0].__name__, r[1], r[2], r[3:])
copy = r[0](*r[1])
copy.__dict__.update(r[2])
print(type(copy).__name__, copy.attr)
print(Plain().__reduce_ex__(2)[2])
attempt("reduce int", lambda: (1).__reduce__())


class Reduced:
    def __reduce__(self):
        return (Reduced, ())


print(Reduced().__reduce_ex__(2))


# __class__ assignment
class Other:
    def hello(self):
        return "hello from Other"


q = Plain()
q.__class__ = Other
print(type(q).__name__, q.hello())
attempt("to int", lambda: setattr(q, "__class__", int))
attempt("not a class", lambda: setattr(q, "__class__", 1))
attempt("int instance", lambda: setattr(1, "__class__", bool))


class Slotted:
    __slots__ = ("x",)


attempt("layout", lambda: setattr(q, "__class__", Slotted))

# the builtin values inherit them
print(None.__eq__(None), None.__repr__(), [].__str__(), (1).__format__("x"), slice(1).__repr__())
print((lambda: 0).__eq__(1), {1: 2}.__str__(), (1.5).__format__(""), [1].__format__(""))
print(Plain().__getstate__(), p.__getstate__())
