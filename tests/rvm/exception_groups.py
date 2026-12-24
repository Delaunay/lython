# BaseExceptionGroup / ExceptionGroup (PEP 654)

def show(f):
    try:
        print(repr(f()))
    except Exception as e:
        print(type(e).__name__, e)

# the constructor
show(lambda: BaseExceptionGroup())
show(lambda: BaseExceptionGroup("a"))
show(lambda: BaseExceptionGroup("a", []))
show(lambda: BaseExceptionGroup(1, [ValueError()]))
show(lambda: BaseExceptionGroup("a", ValueError()))
show(lambda: BaseExceptionGroup("a", {ValueError()}))
show(lambda: BaseExceptionGroup("a", [ValueError(), 1]))
show(lambda: BaseExceptionGroup("a", [ValueError()], 3))
show(lambda: ExceptionGroup("a", [KeyboardInterrupt()]))
show(lambda: ExceptionGroup("a", [ValueError()], x=1))
show(lambda: ExceptionGroup("a", (ValueError(1),)))
show(lambda: ExceptionGroup("", [ValueError(1), TypeError("t")]))

# a group of Exceptions is an ExceptionGroup
print(type(BaseExceptionGroup("a", [ValueError()])).__name__)
print(type(BaseExceptionGroup("a", [KeyboardInterrupt()])).__name__)
print(type(BaseExceptionGroup("a", [ValueError(), SystemExit()])).__name__)
print([c.__name__ for c in ExceptionGroup.__mro__])
print(issubclass(ExceptionGroup, Exception), issubclass(BaseExceptionGroup, Exception))

class B(BaseExceptionGroup):
    pass

class E(ExceptionGroup):
    pass

print(type(B("a", [ValueError()])).__name__, type(B("a", [KeyboardInterrupt()])).__name__)
show(lambda: E("a", [KeyboardInterrupt()]))

# attributes, repr and str
eg = ExceptionGroup("eg", [ValueError(1), TypeError(2)])
print(eg.message, eg.exceptions, eg.args)
print(str(eg), repr(eg))
print(str(ExceptionGroup("one", [ValueError()])))
print(f"{eg!s} / {eg!r}")
g = ExceptionGroup("t", (ValueError(1),))
print(g.exceptions, g.args)
lst = [ValueError(1)]
g = ExceptionGroup("l", lst)
lst.append(TypeError(2))
print(g, g.exceptions, g.args)
print(isinstance(eg, ExceptionGroup), isinstance(eg, BaseExceptionGroup), isinstance(eg, Exception))

# subgroup / split
nested = ExceptionGroup("outer", [ValueError(1), ExceptionGroup("inner", [TypeError(2), ValueError(3)]), KeyError(4)])
print(repr(nested.subgroup(ValueError)))
print(repr(nested.subgroup(TypeError)))
print(repr(nested.subgroup(OSError)))
print(repr(nested.subgroup((TypeError, KeyError))))
print(nested.subgroup(Exception) is nested, nested.subgroup(ExceptionGroup) is nested)
print(repr(nested.subgroup(lambda e: isinstance(e, ValueError) and e.args[0] > 1)))
print(repr(nested.subgroup(lambda e: isinstance(e, ExceptionGroup) and e.message == "inner")))
m, rest = nested.split(ValueError)
print(repr(m))
print(repr(rest))
print(nested.split(Exception)[0] is nested, nested.split(Exception)[1])
print(nested.split(OSError)[0], nested.split(OSError)[1] is nested)
print(repr(nested.split((ValueError, TypeError, KeyError))[0]))
show(lambda: nested.split(1))
show(lambda: nested.subgroup(int))
show(lambda: nested.subgroup((ValueError, 1)))
show(lambda: nested.split())

# the parts keep the class of the group (derive) and its metadata
cause = KeyError("cause")
eg = E("custom", [ValueError(1), TypeError(2)])
eg.__cause__ = cause
m, rest = eg.split(ValueError)
print(type(m).__name__, type(rest).__name__, m.__cause__ is cause, rest.__cause__ is cause)

class Derived(ExceptionGroup):
    def derive(self, excs):
        return Derived(self.message + "!", excs)

d = Derived("d", [ValueError(1), TypeError(2)])
print(repr(d.subgroup(ValueError)), type(d.split(TypeError)[1]).__name__)
print(repr(d.derive([KeyError()])), repr(eg.derive([KeyError()])))
print(type(eg.derive([KeyboardInterrupt()])).__name__)

class BadDerive(ExceptionGroup):
    def derive(self, excs):
        return 1

show(lambda: BadDerive("b", [ValueError(), TypeError()]).split(ValueError))

# raising and catching groups with except
try:
    raise ExceptionGroup("raised", [ValueError(1)])
except ExceptionGroup as e:
    print("caught", repr(e), e.exceptions[0].args)

try:
    raise BaseExceptionGroup("base", [KeyboardInterrupt()])
except Exception:
    print("not an Exception")
except BaseExceptionGroup as e:
    print("base group", e)
