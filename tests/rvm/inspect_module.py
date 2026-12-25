# inspect: CPython's module (without ast / dis / tokenize)
import asyncio
import functools
import inspect
from inspect import Parameter, Signature


def plain(a, b=2, *args, c, d=4, **kwargs):
    """Plain function.

        Indented line.
    """
    return a


def annotated(x: int, /, y: str = "y", *, z: "list[int]" = None) -> bool:
    return True


async def coroutine_fn(delay=0):
    await asyncio.sleep(delay)


def generator_fn():
    yield 1


async def async_generator_fn():
    yield 1


class Base:
    """A base class."""
    attr = 1

    def __init__(self, value, *, flag=False):
        self.value = value

    def method(self, x, y=0):
        return x + y

    @classmethod
    def factory(cls, n):
        return cls(n)

    @staticmethod
    def helper(q):
        return q

    @property
    def prop(self):
        return self.value


class Child(Base):
    def method(self, x, y=1):
        return super().method(x, y)


# signature / Parameter
sig = inspect.signature(plain)
print(sig, repr(sig))
for name, param in sig.parameters.items():
    print(name, param.kind, param.kind.description, param.default is Parameter.empty, param)
print(inspect.signature(annotated), inspect.signature(annotated).return_annotation)
print(inspect.signature(annotated).parameters["x"].annotation, inspect.signature(annotated).parameters["z"].annotation)
print(inspect.signature(lambda: None), inspect.signature(lambda *a, **k: None))
print(inspect.signature(Base), inspect.signature(Child), inspect.signature(Base.method),
      inspect.signature(Base(1).method), inspect.signature(Base.factory), inspect.signature(Base.helper))
print(inspect.signature(functools.partial(plain, 1, c=3)))


class Callable:
    def __call__(self, p, q=None):
        pass


print(inspect.signature(Callable()), inspect.signature(type("Empty", (), {})))


@functools.wraps(plain)
def wrapper(*args, **kwargs):
    return plain(*args, **kwargs)


print(inspect.signature(wrapper), inspect.signature(wrapper, follow_wrapped=False), inspect.unwrap(wrapper) is plain)
try:
    inspect.signature(1)
except TypeError as e:
    print("TypeError", e)

# bind / BoundArguments
bound = sig.bind(1, 2, 3, c=5, extra=6)
print(bound, bound.args, bound.kwargs, bound.arguments)
bound = sig.bind_partial(1, c=3)
bound.apply_defaults()
print(bound.arguments)
for args, kwargs in [((), {}), ((1,), {}), ((1,), {"c": 1, "a": 2})]:
    try:
        sig.bind(*args, **kwargs)
    except TypeError as e:
        print("TypeError", e)
print(inspect.signature(annotated).bind(1, z=[2]).arguments)

# building signatures
params = [Parameter("a", Parameter.POSITIONAL_ONLY), Parameter("b", Parameter.POSITIONAL_OR_KEYWORD, default=1),
          Parameter("args", Parameter.VAR_POSITIONAL), Parameter("k", Parameter.KEYWORD_ONLY, annotation=int)]
built = Signature(params, return_annotation=str)
print(built, built == Signature(params, return_annotation=str), built.replace(return_annotation=Signature.empty))
print(params[1].replace(name="renamed", default=None), Parameter("x", Parameter.KEYWORD_ONLY) == Parameter("x", Parameter.KEYWORD_ONLY))
for bad in [lambda: Parameter("1x", Parameter.POSITIONAL_ONLY),
            lambda: Signature([Parameter("b", Parameter.POSITIONAL_OR_KEYWORD, default=1), Parameter("c", Parameter.POSITIONAL_OR_KEYWORD)])]:
    try:
        bad()
    except ValueError as e:
        print("ValueError", e)
print(inspect.getfullargspec(plain))
print(inspect.getcallargs(plain, 1, c=2))
print(inspect.formatannotation(list[int]), inspect.formatannotation(int))

# the predicates
values = [plain, Base, Base(1), Base.method, Base(1).method, generator_fn, generator_fn(), coroutine_fn,
          async_generator_fn, len, inspect, plain.__code__, Base.prop, [].append, lambda: 0, functools.partial(plain)]
for pred in ["isfunction", "isclass", "ismethod", "ismodule", "isgeneratorfunction", "isgenerator",
             "iscoroutinefunction", "isasyncgenfunction", "isbuiltin", "isroutine", "iscode",
             "isdatadescriptor", "isabstract", "isawaitable"]:
    print(pred, [int(getattr(inspect, pred)(v)) for v in values])
import abc


class Abstract(abc.ABC):
    @abc.abstractmethod
    def run(self):
        pass


class Concrete(Abstract):
    def run(self):
        pass


print(inspect.isabstract(Abstract), inspect.isabstract(Concrete), inspect.isabstract(int))
co = coroutine_fn()
print(inspect.iscoroutine(co), inspect.isawaitable(co), inspect.getcoroutinestate(co))
co.close()
print(inspect.getcoroutinestate(co))
gen = generator_fn()
print(inspect.getgeneratorstate(gen))
next(gen)
print(inspect.getgeneratorstate(gen), inspect.getgeneratorlocals(gen))
gen.close()
print(inspect.getgeneratorstate(gen))
print(inspect.iscoroutinefunction(inspect.markcoroutinefunction(lambda: None)))

# members, mro, docs
print([name for name, _ in inspect.getmembers(Child) if not name.startswith("__")])
print([name for name, _ in inspect.getmembers(Child, inspect.isfunction)])
print(inspect.getmembers(Base(5), lambda v: isinstance(v, int)))
print([name for name, _ in inspect.getmembers_static(Child) if not name.startswith("__")])
print(inspect.getmro(Child) == Child.__mro__, inspect.getattr_static(Base(1), "prop").__class__.__name__)
print(inspect.getdoc(plain))
print(repr(inspect.cleandoc("  first\n    second\n      third\n")), inspect.getdoc(Child), inspect.getdoc(Child.method))
print([(a.name, a.kind, a.defining_class.__name__) for a in inspect.classify_class_attrs(Base) if not a.name.startswith("__")])
print(inspect.getmodule(plain).__name__, inspect.getmodule(inspect.signature).__name__, inspect.getmodulename("/a/b/mod.py"))
print(inspect.get_annotations(annotated), inspect.get_annotations(Base))


# the source
print(inspect.getsource(plain))
print(inspect.getsource(Child))
print(inspect.getsource(Base.helper), end="")
lines, start = inspect.getsourcelines(Base.factory)
print(len(lines), lines[0].strip(), start == Base.factory.__code__.co_firstlineno - 1)
print(inspect.getcomments(plain))
try:
    inspect.getsource(len)
except TypeError as e:
    print("TypeError", e)
print(inspect.getfile(plain) == __file__, inspect.getsourcefile(plain) == __file__)

# the frames
frame = inspect.currentframe()
print(frame.f_code.co_name, inspect.getframeinfo(frame).function)


def caller_name():
    return inspect.stack()[1].function


def outer_function():
    return caller_name()


print(outer_function(), inspect.stack()[0].function)
info = inspect.getframeinfo(inspect.currentframe())
print(info.lineno > 0, info.code_context[0].strip(), info.index)
print(inspect.getouterframes(inspect.currentframe())[0].function)

# the code flags
print(bool(plain.__code__.co_flags & inspect.CO_VARARGS), bool(plain.__code__.co_flags & inspect.CO_VARKEYWORDS),
      bool(coroutine_fn.__code__.co_flags & inspect.CO_COROUTINE), bool(generator_fn.__code__.co_flags & inspect.CO_GENERATOR))
print(plain.__code__.co_argcount, plain.__code__.co_kwonlyargcount, plain.__code__.co_posonlyargcount,
      annotated.__code__.co_posonlyargcount, plain.__code__.co_varnames)
