# Function attributes: f.__dict__, arbitrary attributes, writable __name__ / __doc__ ...


def f(a, b=2, *, c=3):
    "doc of f"
    return a + b + c


def bare(x):
    return x


print(f.__dict__)
print(f.__name__, f.__qualname__, f.__doc__, f.__module__)
print(f.__defaults__, f.__kwdefaults__, bare.__defaults__, bare.__kwdefaults__)

# arbitrary attributes
f.attr = 1
f.other = [1, 2]
print(f.attr, f.other, f.__dict__)
print(hasattr(f, "attr"), hasattr(f, "nope"), getattr(f, "nope", 7))
setattr(f, "k", 8)
print(f.k, sorted(vars(f)))
f.__dict__["w"] = 5
print(f.w)
del f.attr
print("attr" in f.__dict__, hasattr(f, "attr"))
try:
    f.attr
except AttributeError as e:
    print("AttributeError:", e)
try:
    del f.attr
except AttributeError as e:
    print("AttributeError:", e)

# replacing the dict
f.__dict__ = {"z": 3}
print(f.z, f.__dict__)
try:
    f.__dict__ = 1
except TypeError as e:
    print("TypeError:", e)
try:
    del f.__dict__
except TypeError as e:
    print("TypeError:", e)

# __doc__
f.__doc__ = "new doc"
print(f.__doc__)
del f.__doc__
print(f.__doc__)
bare.__doc__ = 42
print(bare.__doc__)

# __name__ / __qualname__ must be strings
f.__name__ = "g"
print(f.__name__, f.__qualname__)
f.__qualname__ = "Q.g"
print(f.__qualname__)
for attr in ["__name__", "__qualname__"]:
    try:
        setattr(f, attr, 1)
    except TypeError as e:
        print("TypeError:", e)
    try:
        delattr(f, attr)
    except TypeError as e:
        print("TypeError:", e)

# __module__
f.__module__ = "mod"
print(f.__module__)
del f.__module__
print(f.__module__)

# __defaults__ / __kwdefaults__
print(f(1))
f.__defaults__ = (10,)
print(f(1), f.__defaults__)
f.__kwdefaults__ = {"c": 100}
print(f(1), f.__kwdefaults__)
f.__defaults__ = None
f.__kwdefaults__ = None
print(f.__defaults__, f.__kwdefaults__)
try:
    f(1)
except TypeError:
    print("TypeError: missing arguments")
try:
    f.__defaults__ = 1
except TypeError as e:
    print("TypeError:", e)
bare.__defaults__ = (5,)
print(bare())
del bare.__defaults__
print(bare.__defaults__)


# lambdas and closures have attributes too
def make():
    n = 0

    def counter():
        counter.calls += 1
        return counter.calls

    counter.calls = n
    return counter


c1 = make()
c2 = make()
c1()
c1()
c2()
print(c1.calls, c2.calls)
lam = lambda: 0
lam.tag = "l"
print(lam.tag)


# a wraps-like decorator
def wraps(wrapped):
    def deco(wrapper):
        for attr in ("__module__", "__name__", "__qualname__", "__doc__"):
            setattr(wrapper, attr, getattr(wrapped, attr))
        wrapper.__dict__.update(wrapped.__dict__)
        wrapper.__wrapped__ = wrapped
        return wrapper

    return deco


def logged(fn):
    @wraps(fn)
    def wrapper(*args, **kwargs):
        wrapper.calls += 1
        return fn(*args, **kwargs)

    wrapper.calls = 0
    return wrapper


def tagged(fn):
    fn.tagged = True
    return fn


@logged
@tagged
def add(x, y):
    "Add two numbers"
    return x + y


print(add(1, 2), add(3, 4), add.calls)
print(add.__name__, add.__qualname__, add.__doc__, add.__module__, add.tagged)
print(add.__wrapped__(5, 6), add.__wrapped__.__name__)


def simple(fn):
    def wrapper(*args):
        return fn(*args)

    wrapper.__name__ = fn.__name__
    wrapper.__doc__ = fn.__doc__
    return wrapper


@simple
def sub(x, y):
    "Subtract"
    return x - y


print(sub(5, 3), sub.__name__, sub.__doc__)


# methods: attributes of the function, seen through bound methods
class C:
    def m(self):
        "method doc"
        return 1


C.m.marker = "M"
obj = C()
print(obj.m.marker, obj.m.__func__.marker, C.m.__dict__)
C.m.__doc__ = "changed"
print(obj.m.__doc__)
try:
    obj.m.z = 1
except AttributeError:
    print("AttributeError: bound method attributes are read only")
