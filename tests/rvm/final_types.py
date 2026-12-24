# The final builtin types can not be subclassed: type 'bool' is not an acceptable base type
import sys
import types


class K:
    __slots__ = ("x",)

    def m(self):
        pass


def g():
    yield 1


class Seq:
    def __getitem__(self, i):
        raise IndexError


finals = [bool, type(None), type(NotImplemented), type(...), type(g), type(len), type(g()), range, slice,
          type(iter([])), type(iter(())), type(iter("é")), type(iter("a")), type(iter(b"")),
          type(iter({}.keys())), type(iter({}.values())), type(iter({}.items())), type(reversed({}.keys())),
          type(reversed({}.values())), type(reversed({}.items())), type(iter(set())), type(iter(range(1))),
          type(iter(range(2**70))), type(reversed([])), type(iter(int, 1)), type(iter(Seq())),
          type(type.__dict__), types.UnionType, type(K().m), type(str.join), type(object.__init__),
          type((1).__add__), type({}.keys()), type({}.values()), type({}.items()), type(K.x),
          type(sys.version_info)]
for t in finals:
    try:
        class X(t):
            pass
        print(t.__name__, "subclassed")
    except TypeError as e:
        print(e)
    try:
        type("Y", (t,), {})
    except TypeError as e:
        print(" type():", e)

# the other builtin types can be
for t in [int, str, list, dict, tuple, set, frozenset, bytes, float, complex, object, type, property,
          staticmethod, classmethod, super, zip, map, filter, enumerate, reversed, types.GenericAlias,
          types.SimpleNamespace, type(sys), BaseException, ExceptionGroup]:
    class Z(t):
        pass
    print(t.__name__, Z.__mro__[1].__name__)
