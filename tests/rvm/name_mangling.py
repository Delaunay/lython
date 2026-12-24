# private name mangling: `__x` in a class is `_Class__x`


class A:
    __x = 1
    __y__ = 2  # dunder names are kept
    _z = 3
    __w_ = 4
    __ann: int = 5
    __bare: str

    def __f(self, __a, *, __k=1):
        return __a + __k

    def __g(self, __a: int, *, __k: str = "k") -> None:
        pass

    def store(self):
        self.__h = 6
        self.__h += 1
        return self.__h

    def nested(self):
        def inner():
            return self.__h

        return inner(), [self.__h for _ in range(1)], (lambda: self.__h)(), f"{self.__h}"

    def drop(self):
        del self.__h
        return hasattr(self, "_A__h")

    def call(self):
        r = [self.__f(1, _A__k=2), self.__f(_A__a=3), A.__f(self, 5)]
        try:
            self.__f(__a=3)  # keyword argument names are not mangled
        except TypeError as exc:
            r.append(str(exc))
        return r

    class __Inner:
        __v = 7

        def get(self):
            return self.__v, sorted(k for k in type(self).__dict__ if "v" in k)

    def inner(self):
        return self.__Inner().get()

    def kw(self, **k):
        return k

    def callkw(self):
        return self.kw(__z=1)

    def glob(self):
        global __gg
        __gg = 8
        return __gg

    def strings(self):
        # strings are not mangled
        return getattr(self, "__x", "none"), hasattr(A, "__x"), getattr(A, "_A__x")

    def local(self):
        __n = 1

        def inner():
            nonlocal __n
            __n += 1
            return __n

        r = inner()
        return r, sorted(k for k in locals() if "n" in k)

    def matching(self, v):
        match v:
            case {"k": __a, **__rest}:
                return __a, __rest, sorted(locals())
            case [__first, *__others]:
                return __first, __others, sorted(locals())

    def unpack(self):
        __a, *__b = 1, 2, 3
        for __i in range(1):
            pass
        try:
            raise KeyError("k")
        except KeyError as __e:
            r = str(__e)
        return sorted(locals())

    def lambdas(self):
        return (lambda __p=1: __p)(), (lambda: __class__)() if False else None

    @staticmethod
    def __static():
        return "static"

    __alias = __f

    def same(self):
        return A.__alias is A.__f, A.__static()


print(sorted(k for k in A.__dict__ if not (k.startswith("__") and k.endswith("__")) or k == "__y__"))
print(A.__annotations__)
print(A._A__g.__annotations__, A._A__g.__kwdefaults__)
print(A._A__f.__name__, A._A__f.__qualname__, A._A__Inner.__name__, A._A__Inner.__qualname__)
a = A()
print(a.store(), a.nested(), a.drop())
print(a.call())
print(a.inner())
print(a.callkw())
print(a.glob(), "_A__gg" in globals(), "__gg" in globals())
print(a.strings())
print(a.local())
print(a.matching({"k": 1, "z": 2}), a.matching([1, 2, 3]))
print(a.unpack())
print(a.lambdas())
print(a.same())
try:
    A.__x
except AttributeError as exc:
    print("AttributeError:", exc)
try:
    a.__f
except AttributeError as exc:
    print("AttributeError:", exc)


# the leading underscores of the class name are stripped, a class made of underscores
# does not mangle
class _B:
    __x = 1


class __:
    __x = 1


class ___C__:
    __x = 1


print([k for k in _B.__dict__ if "x" in k], [k for k in __.__dict__ if "x" in k])
print([k for k in ___C__.__dict__ if "x" in k])


# the class body
class CM:
    def __enter__(self):
        return 1

    def __exit__(self, *args):
        pass


class E:
    try:
        raise KeyError
    except KeyError as __e:
        r = "caught"
    for __i in range(1):
        pass
    with CM() as __fh:
        pass
    (__wal := 3)
    del __wal
    __t, *__s = 1, 2, 3
    __c = 1
    __c += 1
    __gen = list(x for x in [__c])


print(sorted(k for k in E.__dict__ if not k.startswith("__")))


# subclasses do not see the private names of their base
class Base:
    __secret = "base"

    def reveal(self):
        return self.__secret


class Derived(Base):
    __secret = "derived"

    def mine(self):
        return self.__secret

    def theirs(self):
        return self.__hidden


d = Derived()
print(d.reveal(), d.mine())
try:
    d.theirs()
except AttributeError as exc:
    print("AttributeError:", exc)


# a class nested in a function: the free names are mangled too
def outside():
    class F:
        __v = 1

        def m(self):
            return __v

    try:
        return F().m()
    except NameError as exc:
        return str(exc)


print(outside())


# any object: obj.__secret in the class G reads obj._G__secret
class G:
    def m(self, obj):
        return obj.__secret


class H:
    pass


h = H()
h._G__secret = "ok"
print(G().m(h))
try:
    G().m(H())
except AttributeError as exc:
    print("AttributeError:", exc)


# class keywords are not mangled
class P:
    def __init_subclass__(cls, **kwargs):
        print(cls.__name__, kwargs)


class Q(P, __k=1):
    pass


# imports
class Imp:
    from importpkg.helpers import __secret
    from importpkg.helpers import __secret as __alias

    try:
        import __nomodule
    except ImportError as exc:
        print(type(exc).__name__, exc)
    try:
        import __nomodule.sub  # the module is not mangled, the variable is
    except ImportError as exc:
        print(type(exc).__name__, str(exc).split("'")[1].split(".")[0])

    def get(self):
        return self.__secret, self.__alias


print(Imp().get(), sorted(k for k in Imp.__dict__ if "Imp" in k))
