# compile(), exec() and eval()
import sys

# eval: expressions, the caller's globals and locals by default
x = 10
print(eval("x + 1"))
print(eval("  x * 2"))  # eval() ignores the leading spaces of a string
print(eval("[i * i for i in range(4)]"))
print(eval("(lambda a, b=2: a * b)(21)"))
print(eval("{'a': 1, **{'b': 2}}"))
print(eval(b"x - 1"))
print(eval("x if x > 5 else -x  # comment"))


def in_function():
    y = 3
    z = [1, 2]
    print(eval("x + y"))
    print(eval("[v * y for v in z]"))
    print(eval("y", {"y": "global y"}))
    print(eval("y", {"y": "global y"}, {"y": "local y"}))
    # exec writes to the dict of the locals, not to the variables
    exec("y = 100\nw = 5")
    print(y)


in_function()

# exec at module level: the module namespace
exec("exec_global = x * 3")
print(exec_global)
print(exec("pass"))

# a namespace dict: __builtins__ is added, the functions and classes are bound to it
ns = {"__name__": "generated"}
exec(
    """
counter = 0

def bump(n=1):
    global counter
    counter += n
    return counter

class Point:
    def __init__(self, x, y):
        self.x, self.y = x, y

    def __repr__(self):
        return f"Point({self.x}, {self.y})"
""",
    ns,
)
print("__builtins__" in ns, sorted(k for k in ns if k != "__builtins__"))
print(ns["bump"](), ns["bump"](5), ns["counter"])
print(ns["bump"].__module__, ns["Point"].__module__, ns["Point"].__qualname__)
print(ns["Point"](1, 2))
print(ns["bump"].__globals__ is ns)

# without __name__ in the globals
anon = {}
exec("def f(): pass\nclass C: pass", anon)
print(anon["f"].__module__, anon["C"].__module__)

# globals and locals: the module level names go to the locals, the functions see the globals
g = {"base": 100}
loc = {}
exec(
    """
a = base + 1
def get_base():
    return base
b = get_base()
global gl
gl = 'in globals'
items = [a + i for i in range(3)]
""",
    g,
    loc,
)
print(sorted(loc), loc["a"], loc["b"], loc["items"])
print(g["gl"], "a" in g)

g = {}
loc = {"hidden": 1}
exec("try:\n    (lambda: hidden)()\nexcept NameError as e:\n    print('NameError:', e)", g, loc)
g3 = {}
g3["g3"] = g3
exec("print(sorted(locals()), globals() is g3)", g3, {"k": 1})


# locals is a dict subclass: its __getitem__ / __missing__ / __setitem__
class Namespace(dict):
    def __missing__(self, key):
        if key.startswith("a"):
            return key.upper()
        raise KeyError(key)

    def __setitem__(self, key, value):
        dict.__setitem__(self, key, value * 2)


ns2 = Namespace()
exec("print(abc)\nv = 21\nprint(v)", {}, ns2)
print(dict(ns2))

# del, augmented assignment, a code object run twice
d = {"n": 0, "gone": 1}
code = compile("n += 1\nif 'gone' in dir():\n    del gone", "<counter>", "exec")
exec(code, d)
exec(code, d)
print(d["n"], "gone" in d)

# compile: code objects
c = compile("1 + 2", "<expr>", "eval")
print(type(c).__name__, c.co_name, c.co_filename, c.co_firstlineno)
print(eval(c), eval(c, {}))
r = repr(compile("pass", "<string>", "exec"))
print(r.startswith("<code object <module> at 0x"), r.endswith(', file "<string>", line 1>'))
print(compile("a = 1", "file.py", "exec").co_filename)
print(eval(compile("x * 2", "<s>", "exec")))  # exec code evaluates to None

# single: the values of the expression statements are shown by sys.displayhook
exec(compile("1 + 1", "<single>", "single"))
exec(compile("None", "<single>", "single"))
exec(compile("if True:\n    'shown'\n    print('printed')\n", "<single>", "single"))
exec(compile("def f():\n    'not shown'\nf()", "<s>", "exec"))
import builtins

print(builtins._)


def hook(value):
    print("hook:", value)


sys.displayhook = hook
exec(compile("[1, 2]", "<single>", "single"))
exec(compile("None", "<single>", "single"))
sys.displayhook = sys.__displayhook__
exec(compile("'back'", "<single>", "single"))


# SyntaxError of the source
def syntax_error(source, mode="exec", filename="<test>"):
    try:
        compile(source, filename, mode)
    except SyntaxError as e:
        return e
    return None


for source, mode in [("x = (", "exec"), ("def f():\n  return 1\n x = 2\n", "exec"), ("if 1:\npass\n", "exec")]:
    e = syntax_error(source, mode)
    print(type(e).__name__, e.filename, e.lineno)

e = syntax_error("print(1)\nreturn 3\n")
print(type(e).__name__, repr(e.msg), e.filename, e.lineno, str(e))
e = syntax_error("x = 1", "eval")
print(type(e).__name__, repr(e.msg), e.lineno)
e = syntax_error("1\n2\n", "single")
print(type(e).__name__, repr(e.msg), e.lineno)
e = syntax_error("a = '\0'")
print(type(e).__name__, e.msg, e.lineno, e.filename)
print(isinstance(e, Exception), issubclass(IndentationError, SyntaxError), issubclass(TabError, IndentationError))

try:
    exec("def broken(:\n    pass")
except SyntaxError as e:
    print("exec:", type(e).__name__, e.filename, e.lineno)
try:
    eval("1 +* 2")
except SyntaxError as e:
    print("eval:", type(e).__name__, e.filename, e.lineno)

# SyntaxError made by the program
e = SyntaxError("bad thing", ("/some/dir/mod.py", 3, 5, "text\n", 3, 6))
print(str(e), e.msg, e.filename, e.lineno, e.offset, repr(e.text), e.end_lineno, e.end_offset)
print(str(SyntaxError("only msg")), SyntaxError("only msg").lineno, SyntaxError().msg)
print(str(SyntaxError("m", ("f.py", None, None, None))))
print(str(SyntaxError("m", (None, 7, None, None))))
print(SyntaxError("a", "b", "c").args)
try:
    raise IndentationError("custom", ("<x>", 1, 1, "  y", 1, 2))
except SyntaxError as e:
    print(type(e).__name__, e)

# argument errors
for call in [
    lambda: exec(1),
    lambda: eval([]),
    lambda: exec("x", []),
    lambda: exec("x", {}, 3),
    lambda: compile("x", "f", "bad"),
    lambda: compile(1, "f", "exec"),
]:
    try:
        call()
    except (TypeError, ValueError) as e:
        print(type(e).__name__, e)

# the exceptions of the code go through exec / eval
try:
    exec("def boom():\n    raise KeyError('k')\nboom()", {})
except KeyError as e:
    print("KeyError", e)
try:
    eval("undefined_name")
except NameError as e:
    print("NameError", e)

# nested exec / eval
print(eval("eval('exec(\"q = 5\", d) or d[\"q\"]', {'d': {}})"))


# a namedtuple like class factory generating its methods from source
def record(typename, field_names):
    fields = tuple(field_names.replace(",", " ").split())
    args = ", ".join(fields)
    reprs = ", ".join(f"{f}={{self.{f}!r}}" for f in fields)
    source = (
        f"def __new__(_cls, {args}):\n"
        f"    return _tuple_new(_cls, ({args},))\n"
        f"def __repr__(self):\n"
        f"    {', '.join(fields)}, = self\n"
        f"    self = _Self({args})\n"
        f"    return f'{typename}({reprs})'\n"
    )
    namespace = {"_tuple_new": tuple.__new__, "_Self": None, "__name__": f"record_{typename}"}
    exec(source, namespace)

    class_namespace = {
        "__slots__": (),
        "_fields": fields,
        "__new__": namespace["__new__"],
        "__repr__": namespace["__repr__"],
    }
    for index, name in enumerate(fields):
        class_namespace[name] = property(lambda self, i=index: self[i])
    cls = type(typename, (tuple,), class_namespace)

    class _Self:
        def __init__(self, *values):
            for name, value in zip(fields, values):
                setattr(self, name, value)

    namespace["_Self"] = _Self
    return cls


Point3 = record("Point3", "x, y z")
p = Point3(1, 2, z=3)
print(p, p.x + p.y + p.z, tuple(p), isinstance(p, tuple), Point3.__new__.__module__)
try:
    Point3(1, 2)
except TypeError as e:
    print("TypeError", e)


# dataclasses' _create_fn: a function returning the generated function, with locals
def create_fn(name, args, body, *, globals=None, locals=None):
    if locals is None:
        locals = {}
    args = ",".join(args)
    body = "\n".join(f"  {b}" for b in body)
    txt = f" def {name}({args}):\n{body}"
    local_vars = ", ".join(locals.keys())
    txt = f"def __create_fn__({local_vars}):\n{txt}\n return {name}"
    ns = {}
    exec(txt, globals, ns)
    return ns["__create_fn__"](**locals)


init = create_fn(
    "__init__",
    ["self", "a", "b=_b_default"],
    ["self.a = a", "self.b = b", "self.total = _sum((a, b))"],
    globals={"__name__": "dc"},
    locals={"_b_default": 7, "_sum": sum},
)


class DC:
    __init__ = init


o = DC(1)
print(o.a, o.b, o.total, init.__name__, init.__qualname__, init.__module__)
o = DC(2, 3)
print(o.a, o.b, o.total)
