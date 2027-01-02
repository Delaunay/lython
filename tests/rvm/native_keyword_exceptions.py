# the exceptions take no keyword but their own: only ImportError (name, path) declares python's
# parameter names (Native::keywords), the others reject every keyword (VM::check_keywords)


def check(label, fn):
    try:
        print(label, "->", repr(fn()))
    except BaseException as e:
        print(label, type(e).__name__ + ":", e)


# the exceptions that take no keyword at all reject every keyword, python's included
check("TypeError", lambda: TypeError(name=1))
check("ValueError", lambda: ValueError(x=1))
check("OSError", lambda: OSError(name=1))
check("SyntaxError", lambda: SyntaxError(msg="m"))
check("IndexError", lambda: IndexError(msg="m"))
check("ZeroDivisionError", lambda: ZeroDivisionError(divisor=0))
check("SystemExit", lambda: SystemExit(code=1))
check("StopIteration", lambda: StopIteration(value=1))
check("Exception", lambda: Exception(note="n"))


class E(Exception):
    pass


check("E", lambda: E(x=1))

# the arguments and the str() of an exception are the same as python's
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

# exec / eval: python 3.12 rejects every keyword of exec()
check("exec foo", lambda: exec("1", foo=1))

# open() is the python io.open of lib/io.py: without the standard library it is not there
import io

print("io.open", io.open is open)