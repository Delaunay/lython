# The comptime module (lython only, docs/comptime.rst "Code builders"): functions of the module
# build code out of node objects at compile time, splice(code) puts it in the module. The
# expected output is written by hand
import comptime as ct
from comptime import splice, Name, Constant, Attribute, Call, BinOp, Compare, Return, FunctionDef


# methods made from a list of fields
def getter(field):
    return FunctionDef("get_" + field, ["self"], [Return(Attribute(Name("self"), field))])


def init(fields):
    body = [ct.Assign(Attribute(Name("self"), f), Name(f)) for f in fields]
    return FunctionDef("__init__", ["self"] + fields, body)


# a pure function: its calls run at compile time (a plain global would not: it can change)
def point_fields():
    return ["x", "y", "z"]


class Point:
    splice(init(point_fields()))
    splice([getter(f) for f in point_fields()])

    def total(self):
        return self.x + self.y + self.z


p = Point(1, 2, 3)
print(p.get_x(), p.get_y(), p.get_z(), p.total())


# an expression: unrolled at compile time
def power(n):
    body = Name("x")
    for _ in range(n - 1):
        body = BinOp(body, "*", Name("x"))
    return ct.Lambda(["x"], body)


cube = splice(power(3))
print(cube(3), cube(-2))


# expressions inside functions
def scaled(x):
    return splice(BinOp(Name("x"), "*", BinOp(2, "**", 10)))


print(scaled(3))


# statements at module level: a function made of a table, an assignment
def dispatch(name, table):
    body = []
    for key, value in table:
        body.append(ct.If(Compare(Name("key"), "==", key), [Return(value)]))
    body.append(ct.Raise(Call(Name("KeyError"), [Name("key")])))
    return FunctionDef(name, ["key"], body)


splice(dispatch("color", [("red", 1), ("green", 2), ("blue", 3)]))
splice(ct.Assign(Name("answer"), BinOp(40, "+", Constant(2))))
print(color("green"), color("blue"), answer)
try:
    color("pink")
except KeyError as e:
    print("KeyError", e)


# loops, defaults, keyword only parameters, *args / **kwargs, lambdas
splice(
    FunctionDef(
        "summary",
        ["first", "*rest", "sep", "**options"],
        [
            ct.Assign(Name("total"), Name("first")),
            ct.For(Name("v"), Name("rest"), [ct.AugAssign(Name("total"), "+", Name("v"))]),
            Return(BinOp(Call(Name("str"), [Name("total")]), "+", BinOp(Name("sep"), "+", Call(Name("str"), [Call(Name("len"), [Name("options")])])))),
        ],
    )
)
print(summary(1, 2, 3, sep=":", a=1, b=2))
splice(FunctionDef("greet", ["name", "greeting"], [Return(BinOp(Name("greeting"), "+", Name("name")))], defaults=["hello "]))
print(greet("bob"), greet("ann", "hi "))
pairs = splice(ct.Lambda(["a", "b"], ct.Tuple([Name("b"), Name("a")])))
print(pairs(1, 2))


# a class made entirely of nodes, with a base, a decorator and a fresh name
def make_class(name, base, value):
    tmp = ct.gensym("cache")
    return ct.ClassDef(
        name,
        [Name(base)],
        [
            ct.Assign(Name(tmp), Constant(value)),
            FunctionDef("value", ["cls"], [Return(Attribute(Name("cls"), tmp))], decorators=[Name("classmethod")]),
        ],
    )


splice(make_class("Settings", "object", 42))
print(Settings.value(), [k for k in Settings.__dict__ if k.startswith("_ct_")] != [])


# values made at compile time captured by value: a function made by a factory, a list
def make_adder(n):
    def add(x):
        return x + n

    return add


plus10 = splice(Constant(make_adder(10)))
names = splice(Constant(["a", "b"]))
print(plus10(5), names)

# the nodes are plain objects
node = BinOp(Name("a"), "+", 1)
print(node, node.op, node.left.id, BinOp._fields, isinstance(node, ct.Node))
try:
    Name()
except TypeError as e:
    print("TypeError", e)

# splice only runs at compile time
late = [ct.splice]
try:
    late[0](node)
except RuntimeError as e:
    print("RuntimeError", e)
