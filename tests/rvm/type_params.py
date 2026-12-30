# type parameters of functions and classes (PEP 695): def f[T](), class C[T]
def f[T](x: T) -> T:
    return x
print(f.__type_params__, f(1), f.__annotations__)
class C[T]:
    def m(self, x: T) -> T: return x
print(C.__type_params__, C.__bases__, C.__mro__, C.__parameters__, C.__orig_bases__)
print(C[int], type(C[int]), C[int].__origin__, C[int].__args__, type(C[int]()).__name__)
print(C[int] == C[int], C[int].__parameters__)
T = C.__type_params__[0]
print(T.__bound__, T.__constraints__, T.__name__, type(T), T.__covariant__, T.__contravariant__, T.__infer_variance__)
def g[T: int, U: (int, str), *Ts, **P](): pass
print(g.__type_params__)
a,b,c,d = g.__type_params__
print(a.__bound__, a.__constraints__, b.__bound__, b.__constraints__)
print(type(c), type(d), c.__name__)
class D[T](list): pass
print(D.__bases__, D.__mro__, D.__orig_bases__)
print(f.__type_params__[0] is f.__type_params__[0], f.__type_params__[0] == T)
class E[T]:
    x: T
    def h[U](self, a: U) -> T: ...
print(E.h.__type_params__, E.__annotations__, E.h.__annotations__)
lam = lambda: 0
print(lam.__type_params__)
def plain(): pass
print(plain.__type_params__)
class Plain: pass
print(Plain.__type_params__ if hasattr(Plain,'__type_params__') else 'no')
print(Plain.__type_params__)
class F[T](C[T]): pass
print(F.__bases__, F.__orig_bases__, F.__parameters__)
@lambda fn: fn
def k[T](): pass
print(k.__type_params__, k.__name__, k.__qualname__)
def outer():
    def inner[T](): return T
    return inner
print(outer().__qualname__, outer()())

# the decorated function is what the body sees
calls = []
def trace(fn):
    def wrapper(*args):
        calls.append(args)
        return fn(*args)
    return wrapper

@trace
def fact[T](n: T) -> T:
    return 1 if n <= 1 else n * fact(n - 1)

print(fact(4), calls, fact.__name__, fact.__type_params__)

# defaults and keyword only defaults evaluated in the enclosing scope, before the type params
log = []
def note(x):
    log.append(x)
    return x

def deco(tag):
    log.append(tag)
    return lambda f: f

@deco("d1")
@deco("d2")
def g[T](a: T = note(1), *, b: T = note(2), c=note(3), d) -> T:
    return a, b, c, d

print(log, g(d=4), g.__defaults__, g.__kwdefaults__, g.__qualname__)

class K:
    X = 10
    def m[T](self, x: T = X) -> T:
        return x
    def __p[T](self):
        return T
    @classmethod
    def c[T](cls):
        return cls, T
    @staticmethod
    def s[T](x: T) -> T:
        return x
    def call(self):
        return self.__p()

print(K().m(), K().m(3), K.m.__qualname__, K.m.__type_params__, K().call(), K.c(), K.s(5))
print(sorted(k for k in K.__dict__ if not k.startswith('__')))

# generic classes
class Box[T]:
    """A box."""
    kind: T
    def __init__(self, item: T):
        self.item = item
    def get(self) -> T:
        return self.item
    def same(self):
        return Box
    def __repr__(self):
        return f"Box({self.item!r})"

b = Box(1)
print(b, b.get(), Box.__doc__, Box.__qualname__, Box.get.__qualname__, b.same() is Box, Box.__annotations__)
print(Box[int], Box[int](2), Box[int](2).__orig_class__, Box[str] == Box[str], Box[int] != Box[str])
print(list(Box.__dict__)[:3])

class Sub(Box[int]):
    pass
print(Sub.__bases__, Sub.__orig_bases__, Sub.__parameters__, Sub.__type_params__, Sub(3).get())

class Pair[K, V](Box[K]):
    def __init__(self, k: K, v: V):
        super().__init__(k)
        self.v = v
print(Pair.__bases__, Pair.__mro__, Pair.__parameters__, Pair(1, 2).get(), Pair[int, str])
print(Pair[int, str][()] if False else Pair[int, str].__args__)

for bad in (lambda: Box[int, str], lambda: Pair[int], lambda: Sub[int], lambda: isinstance(1, Box[int]),
            lambda: issubclass(int, Box[int])):
    try:
        bad()
    except TypeError as e:
        print("TypeError", e)

class Var[*Ts]:
    pass
print(Var[int, str, bytes].__args__, Var.__parameters__)

# generic classes in functions and nested type params
def make():
    class Local[T]:
        def m[U](self, a: T, b: U) -> tuple[T, U]:
            return a, b
    return Local
L = make()
print(L.__qualname__, L.m.__qualname__, L.m.__type_params__, L().m(1, "x"), L.__type_params__)

# bounds and constraints, evaluated lazily and once
def h[T: Later, U: (int, Later), V]():
    pass
T, U, V = h.__type_params__
try:
    T.__bound__
except NameError as e:
    print("NameError", e)
class Later:
    pass
print(T.__bound__, U.__constraints__, V.__bound__, V.__constraints__, T.__constraints__, U.__bound__)
# `Later` is a name of the module and so is the integer bound to it: a name has one type
# (see the "one name, one type" rule), the program keeps the class in another name and binds
# the integer to a name of its own
Other = Later
Value = 1
print(T.__bound__, U.__constraints__)

# the type params are visible in the body, a closure keeps them
def outer[T]():
    def inner():
        return T
    return inner
print(outer()(), outer()() is outer.__type_params__[0])

def gen[T](n: T):
    yield from range(n)
print(list(gen(3)), gen.__type_params__)

# type aliases with bounds
type A[T: int, U: (str, bytes)] = dict[T, U]
TA, UA = A.__type_params__
print(A.__value__, TA.__bound__, UA.__constraints__, A[int, str])

# __type_params__ of the plain functions and classes
# `f` is the name of a function of the module above: a name has one type, the lambda is bound
# to a name of its own
lam = lambda: 0
lam.__type_params__ = (TA,)
print(lam.__type_params__, (lambda: 0).__type_params__, int.__type_params__)
try:
    lam.__type_params__ = [TA]
except TypeError as e:
    print("TypeError", e)
class Q:
    pass
Q.__type_params__ = (1,)
print(Q.__type_params__)

# errors in the annotation scope and in the body name the function
def boom[T: 1 / 0]():
    return T
try:
    boom.__type_params__[0].__bound__
except ZeroDivisionError as e:
    print("ZeroDivisionError", e)
try:
    class Fail[T](Undefined):
        pass
except NameError as e:
    print("NameError", e)
