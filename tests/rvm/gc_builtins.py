# the builtin classes must survive the collections: some of them (ellipsis, dict_keys,
# mappingproxy, ...) are only referenced by the VM, not by the builtins
def churn():
    junk = None
    for i in range(200000):
        junk = [i]
    return junk


class C:
    x = 1

    def m(self):
        return self


def gen():
    yield 1


def touch(make):
    churn()
    value = make()
    churn()
    cls = type(value)
    text = repr(value)
    if " at 0x" in text or text.startswith(("<built-in method", "<method-wrapper")) or cls.__name__ == "mappingproxy":
        text = ""  # addresses and namespace orders differ
    print(cls.__name__, cls is type(make()), text)


d = {"a": 1, "b": 2}
values = [
    lambda: None,
    lambda: True,
    lambda: 1,
    lambda: 10**30,
    lambda: 1.5,
    lambda: 1j,
    lambda: "s",
    lambda: b"b",
    lambda: [1],
    lambda: (1,),
    lambda: {1: 2},
    lambda: {1},
    lambda: frozenset([1]),
    lambda: range(3),
    lambda: slice(1, 2),
    lambda: ...,
    lambda: NotImplemented,
    lambda: d.keys(),
    lambda: d.values(),
    lambda: d.items(),
    lambda: C.__dict__,
    lambda: C,
    lambda: C(),
    lambda: C().m,
    lambda: touch,
    lambda: len,
    lambda: [].append,
    lambda: list.append,
    lambda: int.__add__,
    lambda: (1).__add__,
    lambda: gen(),
    lambda: iter([1]),
    lambda: iter((1,)),
    lambda: iter("a"),
    lambda: iter("\xe9"),
    lambda: iter(b"a"),
    lambda: iter(d),
    lambda: iter(d.values()),
    lambda: iter(d.items()),
    lambda: reversed(d),
    lambda: reversed(d.values()),
    lambda: reversed(d.items()),
    lambda: iter({1}),
    lambda: iter(range(3)),
    lambda: iter(range(10**20)),
    lambda: reversed([1]),
    lambda: reversed((1,)),
    lambda: iter(int, 1),
    lambda: zip(),
    lambda: map(abs, []),
    lambda: filter(None, []),
    lambda: enumerate([]),
    lambda: property(lambda self: 1),
    lambda: staticmethod(len),
    lambda: classmethod(len),
    lambda: object(),
    lambda: type,
    lambda: ValueError("v"),
    lambda: KeyError("k"),
    lambda: StopIteration(1),
    lambda: UnicodeDecodeError("utf-8", b"\xff", 0, 1, "invalid start byte"),
]
for make in values:
    touch(make)

# the methods of the internal classes
churn()
print(list(d.keys()), list(d.values()), list(d.items()))
print(len(d.keys()), "a" in d.keys(), ("a", 1) in d.items(), 2 in d.values())
print(sorted(d.keys() | {"c"}), sorted(d.keys() & {"a"}), sorted(d.items() - {("a", 1)}))
print(list(reversed(d.keys())), list(reversed(d.values())))
churn()
proxy = C.__dict__
print(proxy["x"], "m" in proxy, proxy.get("y", 0), type(proxy.keys()).__name__)
print(repr(...), repr(Ellipsis), ... is Ellipsis, type(...)() if False else 0)
print(repr(NotImplemented), type(NotImplemented).__name__)

# the exception classes raised by the VM itself
undefined_name = None
del undefined_name
errors = [
    lambda: 1 / 0,
    lambda: [][1],
    lambda: {}[1],
    lambda: undefined_name,
    lambda: int("x"),
    lambda: None.x,
    lambda: 1 + "s",
    lambda: next(iter([])),
    lambda: 2 ** -1 // 0,
    lambda: b"\xff".decode(),
    lambda: "\xff".encode("ascii"),
    lambda: [].pop(),
]
for fail in errors:
    churn()
    try:
        fail()
    except Exception as e:
        print(type(e).__name__, type(e).__mro__[1].__name__)
churn()
try:
    import nomodule
except ImportError as e:
    print(type(e).__name__, type(e).__mro__[1].__name__)
