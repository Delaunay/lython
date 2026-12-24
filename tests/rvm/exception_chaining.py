# Exception chaining: __context__ (implicit), __cause__ and __suppress_context__ (raise ... from)


def show(e):
    print(repr(e), "context:", repr(e.__context__), "cause:", repr(e.__cause__),
          "suppress:", e.__suppress_context__)


def caught(f):
    try:
        f()
    except BaseException as e:
        show(e)
        return e


e = ValueError("fresh")
show(e)


# raised while handling another exception
def in_except():
    try:
        raise KeyError("first")
    except KeyError:
        raise ValueError("second")


caught(in_except)


# native errors too
def native_in_except():
    try:
        {}["missing"]
    except KeyError:
        1 / 0


caught(native_in_except)


# in a function called by the handler
def helper():
    raise TypeError("from helper")


def called_from_except():
    try:
        raise KeyError("k")
    except KeyError:
        helper()


caught(called_from_except)


# the innermost exception being handled
def nested():
    try:
        raise KeyError("outer")
    except KeyError:
        try:
            raise IndexError("inner")
        except IndexError:
            raise ValueError("innermost")


e = caught(nested)
show(e.__context__)


# once the handler is done, the exception is no longer handled
def after_handler():
    try:
        raise KeyError("done")
    except KeyError:
        pass
    raise ValueError("after")


caught(after_handler)


def after_nested_handler():
    try:
        raise KeyError("outer")
    except KeyError:
        try:
            raise IndexError("inner")
        except IndexError:
            pass
        raise ValueError("back in outer")


caught(after_nested_handler)


# in a finally clause run by an exception (not by a normal exit)
def in_finally():
    try:
        raise KeyError("body")
    finally:
        raise ValueError("finally")


caught(in_finally)


def in_finally_normal():
    try:
        pass
    finally:
        raise ValueError("finally, no exception")


caught(in_finally_normal)


# in __exit__
class Exits:
    def __enter__(self):
        return self

    def __exit__(self, *args):
        raise RuntimeError("exit")


def in_exit():
    with Exits():
        raise KeyError("with body")


caught(in_exit)


class Swallows:
    def __enter__(self):
        return self

    def __exit__(self, *args):
        return True


def after_swallowed():
    with Swallows():
        raise KeyError("swallowed")
    raise ValueError("after with")


caught(after_swallowed)


# leaving a handler with break / continue / return
def after_break():
    for i in range(3):
        try:
            raise KeyError(i)
        except KeyError:
            if i == 1:
                break
            continue
    raise ValueError("after break")


caught(after_break)


def returns_from_handler():
    try:
        raise KeyError("returned")
    except KeyError:
        return 1


def after_return():
    returns_from_handler()
    raise ValueError("after return")


caught(after_return)


def after_finally_break():
    for i in range(2):
        try:
            raise KeyError("finally break")
        finally:
            break
    raise ValueError("after finally break")


caught(after_finally_break)


# a bare raise keeps the context of the exception
def bare_reraise():
    try:
        raise KeyError("k")
    except KeyError:
        try:
            raise ValueError("v")
        except ValueError:
            raise


caught(bare_reraise)


# raising the exception being handled does not make it its own context
def raise_handled():
    try:
        raise KeyError("self")
    except KeyError as e:
        raise e


caught(raise_handled)


# the context is replaced when the exception is raised again
def raise_again():
    try:
        raise KeyError("a")
    except KeyError:
        try:
            raise ValueError("b")
        except ValueError as b:
            saved = b
    try:
        raise IndexError("c")
    except IndexError:
        raise saved


caught(raise_again)


# cycles are broken: a.__context__ is b, b.__context__ is cleared
def cycle():
    try:
        raise ValueError("a")
    except ValueError as a:
        try:
            raise KeyError("b")
        except KeyError as b:
            raise a


e = caught(cycle)
show(e.__context__)


# raise ... from ...
def explicit_cause():
    try:
        raise KeyError("k")
    except KeyError as k:
        raise ValueError("v") from k


caught(explicit_cause)


def cause_class():
    raise ValueError("v") from IndexError


e = caught(cause_class)
show(e.__cause__)


def cause_outside_handler():
    raise ValueError("v") from OSError("never raised")


caught(cause_outside_handler)


def from_none():
    try:
        raise KeyError("hidden")
    except KeyError:
        raise ValueError("v") from None


caught(from_none)


def bad_cause():
    raise ValueError("v") from 1


caught(bad_cause)


# generators: the exception handled by the caller when the generator runs
def gen():
    yield 1
    raise KeyError("in gen")


def gen_in_handler():
    g = gen()
    next(g)
    try:
        raise OSError("caller")
    except OSError:
        next(g)


caught(gen_in_handler)


def handler_gen():
    try:
        raise KeyError("gen handling")
    except KeyError:
        yield 1
        raise ValueError("after yield")


def gen_suspended_in_handler():
    g = handler_gen()
    next(g)
    next(g)


caught(gen_suspended_in_handler)


def stop_gen():
    raise StopIteration("stop")
    yield


caught(lambda: next(stop_gen()))


# except*: the matching part is being handled
def star():
    try:
        raise ExceptionGroup("eg", [ValueError(1), KeyError(2)])
    except* ValueError:
        raise TypeError("in except*")


e = caught(star)
for sub in e.exceptions:
    show(sub)


# the attributes can be set
e = ValueError("set")
e.__context__ = KeyError("ctx")
e.__suppress_context__ = True
show(e)
