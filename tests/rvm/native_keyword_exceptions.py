# the exceptions take no keyword but their own: only ImportError (name, path) declares python's
# parameter names (Native::keywords), the others reject every keyword (VM::check_keywords)


def check(label, fn):
    try:
        print(label, "->", repr(fn()))
    except BaseException as e:
        print(label, type(e).__name__ + ":", e)


# rejected: python's `name` / `obj` of NameError and AttributeError are not lython parameters
check("NameError name", lambda: NameError(name="x"))
check("NameError msg", lambda: NameError(msg="x"))
check("AttributeError", lambda: AttributeError(name="a", obj=1))
check("AttributeError msg", lambda: AttributeError(msg="m"))
check("UnboundLocalError", lambda: UnboundLocalError(name="x"))
check("TypeError", lambda: TypeError(name=1))
check("ValueError", lambda: ValueError(x=1))
check("OSError", lambda: OSError(name=1))
check("SyntaxError", lambda: SyntaxError(msg="m"))
check("IndexError", lambda: IndexError(msg="m"))
check("ZeroDivisionError", lambda: ZeroDivisionError(divisor=0))
check("SystemExit", lambda: SystemExit(code=1))
check("StopIteration", lambda: StopIteration(value=1))
check("Exception", lambda: Exception(note="n"))
check("unbound init", lambda: BaseException.__init__(NameError("x"), msg="m"))


class E(Exception):
    pass


check("E", lambda: E(x=1))


# the attributes python gives them are not there either
print("NameError attrs", hasattr(NameError("x"), "name"), hasattr(NameError("x"), "obj"))
print("AttributeError attrs", hasattr(AttributeError("a"), "name"), hasattr(AttributeError("a"), "obj"))
print("dir", "name" in dir(NameError("x")), "obj" in dir(AttributeError("a")))
print("args", NameError("x").args, AttributeError("a").args, str(NameError("x")))
e = NameError("x")
e.name = "n"
print("set", e.name, e.args)

# ImportError(*args, name=None, path=None) is the exception: its keywords are python's
check("ImportError", lambda: ImportError("m", name="n", path="p"))
check("ModuleNotFoundError", lambda: ModuleNotFoundError(name="x"))
i = ImportError("m", name="n", path="p")
print("ImportError attrs", i.name, i.path, i.msg, i.args, repr(str(i)))
check("ImportError foo", lambda: ImportError("m", foo=1))

# exec / eval take python 3.13's globals= / locals= (3.12 rejects them)
g = {}
check("exec globals", lambda: exec("x = 1", globals=g))
print("exec globals", sorted(k for k in g if k != "__builtins__"))
l = {}
check("exec locals", lambda: exec("x = 1", {"x": 5}, locals=l))
print("exec locals", sorted(l))
check("eval", lambda: eval("x + 1", globals={"x": 1}, locals={}))
check("eval locals", lambda: eval("y", globals={}, locals={"y": 7}))
check("exec closure", lambda: exec("1", globals=g, closure=None))
check("exec foo", lambda: exec("1", foo=1))
check("exec closure kw", lambda: exec("1", closure=1))
check("eval closure", lambda: eval("1", closure={}))
check("exec globals type", lambda: exec("1", globals=1))
check("exec both", lambda: exec("1", {}, globals={}))
check("exec too many", lambda: exec("1", {}, {}, {}, {}))

# open() is python code (lib/io.py): its keywords are checked by the call of a python function
check("open foo", lambda: open("x", foo=1))
check("open both", lambda: open("x", "r", mode="r"))

# open() is the python io.open of lib/io.py: without the standard library it is not there
import io

print("io.open", io.open is open, open.__module__)