# sys.exc_info(), sys.exception() and sys._getframe()
import sys

print(sys.exc_info(), sys.exception())

try:
    raise ValueError("outer")
except ValueError as e:
    t, v, tb = sys.exc_info()
    print(t, v is e, tb is e.__traceback__, sys.exception() is e)
    try:
        raise KeyError("inner")
    except KeyError:
        print(sys.exc_info()[0], repr(sys.exception()))
    # back to the outer exception
    print(sys.exc_info()[0], repr(sys.exception()))
    try:
        pass
    finally:
        print("finally", repr(sys.exception()))
print(sys.exc_info(), sys.exception())


# the exception handled by a caller is seen by the functions it calls
def report():
    return repr(sys.exception())


try:
    1 / 0
except ZeroDivisionError:
    print(report())
print(report())


# a finally clause run by an exception
def cleanup():
    try:
        raise TypeError("in try")
    finally:
        print("cleanup sees", repr(sys.exception()))


try:
    cleanup()
except TypeError:
    pass


# generators see the exception of their caller
def gen():
    yield repr(sys.exception())
    try:
        raise IndexError("in gen")
    except IndexError:
        yield repr(sys.exception())
    yield repr(sys.exception())


g = gen()
try:
    raise RuntimeError("caller")
except RuntimeError:
    print(next(g))
print(next(g))
print(next(g))


# frames
def where():
    frame = sys._getframe()
    return frame.f_code.co_name, frame.f_lineno


print(where())


def outer():
    x = 1
    return inner()


def inner():
    y = 2
    frame = sys._getframe()
    caller = sys._getframe(1)
    print(frame.f_code.co_name, caller.f_code.co_name, frame.f_back is caller)
    print(sys._getframe() is frame, sys._getframe(2).f_code.co_name)
    print(sorted(frame.f_locals), caller.f_locals["x"], frame.f_globals is globals())
    print(caller.f_lineno, frame.f_back.f_back.f_back)
    print(type(frame).__name__, frame.f_code.co_filename == __file__, frame.f_builtins is __builtins__.__dict__)
    return frame


frame = outer()
# a frame that returned keeps its last line and its locals
print(frame.f_code.co_name, frame.f_lineno, frame.f_locals["y"], frame.f_back.f_code.co_name)

module_frame = sys._getframe()
print(module_frame.f_code.co_name, module_frame.f_back, module_frame.f_locals is globals())
print(module_frame.f_lineno)
print(module_frame.f_lineno)

for depth in (100, 10**6):
    try:
        sys._getframe(depth)
    except ValueError as e:
        print(e)
print(sys._getframe(-1) is module_frame)
try:
    sys._getframe("a")
except TypeError as e:
    print(e)


class Body:
    name = sys._getframe().f_code.co_name
    caller = sys._getframe(1).f_code.co_name


print(Body.name, Body.caller)
