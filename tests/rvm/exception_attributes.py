# The attributes of the exceptions that are not in their __dict__ (python's getset
# descriptors on BaseException): args, __cause__, __context__, __suppress_context__,
# __traceback__; with_traceback, add_note / __notes__


def attempt(f):
    try:
        print(repr(f()))
    except Exception as err:
        print(type(err).__name__, err)


e = ValueError(1, 2)
print(e.__dict__, e.args, e.__cause__, e.__context__, e.__suppress_context__, e.__traceback__)
e.x = 1
print(e.__dict__)
print(vars(e))

# args is always a tuple
e.args = [3, 4]
print(e.args, e)
e.args = "ab"
print(e.args)
attempt(lambda: setattr(e, "args", 5))
attempt(lambda: delattr(e, "args"))
print("args" in e.__dict__)


class MyError(Exception):
    def __init__(self, value):
        self.value = value
        self.args = (value, value)


m = MyError(3)
print(m.__dict__, m.args, repr(m), str(m))

# __cause__ sets __suppress_context__, the values are checked
e = ValueError()
e.__cause__ = KeyError("k")
print(repr(e.__cause__), e.__suppress_context__)
e.__cause__ = None
print(e.__cause__, e.__suppress_context__)
e.__suppress_context__ = False
print(e.__suppress_context__)
attempt(lambda: setattr(e, "__cause__", 1))
attempt(lambda: setattr(e, "__cause__", KeyError))
attempt(lambda: setattr(e, "__context__", "x"))
attempt(lambda: setattr(e, "__traceback__", 1))
attempt(lambda: setattr(e, "__suppress_context__", 1))
attempt(lambda: delattr(e, "__cause__"))
attempt(lambda: delattr(e, "__context__"))
attempt(lambda: delattr(e, "__traceback__"))
attempt(lambda: delattr(e, "__suppress_context__"))
e.__context__ = TypeError("t")
print(repr(e.__context__), e.__dict__)

# the class attributes are descriptors
for name in ["args", "__cause__", "__context__", "__suppress_context__", "__traceback__",
             "with_traceback", "add_note"]:
    print(name, name in BaseException.__dict__, name in dir(e))
print(type(ValueError.args) is type(ValueError.__traceback__))

# raise ... from sets them
try:
    try:
        raise KeyError("a")
    except KeyError as k:
        raise ValueError("b") from k
except ValueError as v:
    print(repr(v.__cause__), repr(v.__context__), v.__suppress_context__, v.__dict__)

try:
    try:
        raise KeyError("a")
    except KeyError:
        raise ValueError("b")
except ValueError as v:
    print(repr(v.__cause__), repr(v.__context__), v.__suppress_context__)


# __traceback__: an entry per frame, the outermost first
def inner():
    raise IndexError("i")


def outer():
    inner()


try:
    outer()
except IndexError as err:
    tb = err.__traceback__

print(type(tb).__name__, repr(tb)[:21])
lines = []
names = []
t = tb
while t is not None:
    lines.append(t.tb_lineno)
    names.append(t.tb_frame.f_code.co_name)
    t = t.tb_next
print(lines, names)
print(tb.tb_frame is tb.tb_frame, type(tb.tb_frame).__name__, type(tb.tb_frame.f_code).__name__)
print(tb.tb_frame.f_code.co_filename == __file__ if "__file__" in globals() else True)
print(tb.tb_next.tb_next.tb_frame.f_lineno, tb.tb_next.tb_next.tb_frame.f_code.co_qualname)
print(type(tb.tb_lasti).__name__, tb.tb_frame.f_globals is globals())
attempt(lambda: setattr(tb, "tb_lineno", 3))
attempt(lambda: setattr(tb, "tb_frame", 3))
attempt(lambda: setattr(tb, "tb_next", 3))
attempt(lambda: setattr(tb, "tb_next", tb))
last = tb.tb_next.tb_next
tb.tb_next.tb_next = None
print(tb.tb_next.tb_next)
tb.tb_next.tb_next = last

# with_traceback returns the exception. `e` holds exceptions of several types here: the program
# declares it `Any` (the rule of the one name, one type would otherwise reject it)
from typing import Any

e: Any = KeyError("w")
print(e.with_traceback(tb) is e, e.__traceback__ is tb)
print(e.with_traceback(None) is e, e.__traceback__)
attempt(lambda: e.with_traceback(1))
attempt(lambda: e.with_traceback())


# a re-raise keeps the traceback, `raise e` adds to it
def depth(tb):
    n = 0
    while tb is not None:
        n += 1
        tb = tb.tb_next
    return n


def reraise():
    try:
        inner()
    except IndexError:
        raise


def raise_again(err):
    raise err


try:
    reraise()
except IndexError as err:
    print(depth(err.__traceback__))
    try:
        raise_again(err)
    except IndexError as again:
        print(again is err, depth(again.__traceback__))

# a traceback reset to None starts again
try:
    raise ValueError("x").with_traceback(None)
except ValueError as err:
    print(depth(err.__traceback__))
try:
    raise ValueError("x").with_traceback(tb)
except ValueError as err:
    print(depth(err.__traceback__), err.__traceback__.tb_next is tb)

# add_note
e = ValueError("n")
print(hasattr(e, "__notes__"))
e.add_note("first")
e.add_note("second")
print(e.__notes__, e.__dict__)
attempt(lambda: e.add_note(1))
attempt(lambda: e.add_note())
e.__notes__ = "x"
attempt(lambda: e.add_note("third"))
del e.__notes__
e.add_note("again")
print(e.__notes__)

# exception groups: message and exceptions are read only, not in __dict__
g = ExceptionGroup("msg", [ValueError(1), TypeError(2)])
print(g.__dict__, g.message, g.exceptions, g.args)
attempt(lambda: setattr(g, "message", "x"))
attempt(lambda: setattr(g, "exceptions", ()))
attempt(lambda: delattr(g, "message"))
print("message" in BaseExceptionGroup.__dict__, "exceptions" in BaseExceptionGroup.__dict__)
try:
    try:
        raise KeyError("ctx")
    except KeyError:
        raise ExceptionGroup("eg", [ValueError(1), TypeError(2)])
except* ValueError as match:
    print(repr(match.exceptions), repr(match.__context__), match.__traceback__ is not None)
    print(match.message, match.__suppress_context__)
except* TypeError as match:
    print(repr(match.exceptions))
