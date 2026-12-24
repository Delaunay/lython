# try: ... except* E: ... (PEP 654)

def run(f):
    try:
        f()
        print("  -> no exception")
    except BaseException as e:
        print("  ->", repr(e))

def eg():
    return ExceptionGroup("eg", [ValueError(1), TypeError(2), ValueError(3), KeyError(4)])

# each handler gets the part of the group it matches
def split_by_type():
    try:
        raise eg()
    except* ValueError as e:
        print("value", repr(e))
    except* TypeError as e:
        print("type", repr(e))
    except* (KeyError, OSError) as e:
        print("key or os", repr(e))

print("split_by_type")
run(split_by_type)

# what no handler matches is raised again, as a group
def remainder():
    try:
        raise eg()
    except* ValueError:
        print("values handled")

print("remainder")
run(remainder)

# a naked exception is wrapped in a group for the handler
def naked():
    try:
        raise ValueError("naked")
    except* ValueError as e:
        print("handler", repr(e), type(e).__name__, repr(e.exceptions[0]))

print("naked")
run(naked)

# a naked exception no handler matches is raised as is
def naked_unmatched():
    try:
        raise KeyError("k")
    except* ValueError:
        print("not reached")

print("naked_unmatched")
run(naked_unmatched)

# a naked BaseException makes a BaseExceptionGroup
def naked_base():
    try:
        raise KeyboardInterrupt
    except* KeyboardInterrupt as e:
        print(type(e).__name__, repr(e))

print("naked_base")
run(naked_base)

# a handler runs once, the matching happens at every level of the group
def nested():
    try:
        raise ExceptionGroup("outer", [ValueError(1), ExceptionGroup("inner", [ValueError(2), TypeError(3)])])
    except* ValueError as e:
        print("value", repr(e))

print("nested")
run(nested)

# a handler that matches nothing does not run
def no_match():
    try:
        raise ExceptionGroup("eg", [TypeError(1)])
    except* ValueError:
        print("not reached")
    except* TypeError:
        print("type")

print("no_match")
run(no_match)

# the rest of the handlers do not run when everything is matched
def all_matched():
    try:
        raise ExceptionGroup("eg", [TypeError(1)])
    except* Exception as e:
        print("exception", repr(e))
    except* TypeError:
        print("not reached")

print("all_matched")
run(all_matched)

# a bare raise re-raises the match, the result keeps the structure of the original group
def reraise():
    try:
        raise eg()
    except* ValueError:
        print("re-raise values")
        raise
    except* TypeError:
        print("type handled")

print("reraise")
run(reraise)

def reraise_naked():
    try:
        raise ValueError(1)
    except* ValueError:
        raise

print("reraise_naked")
run(reraise_naked)

# raise e is a new raise (its traceback changes)
def raise_e():
    try:
        raise ExceptionGroup("eg", [ValueError(1), TypeError(2)])
    except* ValueError as e:
        raise e

print("raise_e")
run(raise_e)

# the exceptions raised by the handlers and the unhandled ones make a new group
def new_exceptions():
    try:
        raise eg()
    except* ValueError:
        raise OSError("from value")
    except* TypeError:
        raise RuntimeError("from type")

print("new_exceptions")
run(new_exceptions)

def new_exception_only():
    try:
        raise ExceptionGroup("eg", [ValueError(1)])
    except* ValueError:
        raise OSError("replaced")

print("new_exception_only")
run(new_exception_only)

def new_from_naked():
    try:
        raise ValueError(1)
    except* ValueError:
        raise OSError("replaced naked")

print("new_from_naked")
run(new_from_naked)

def raised_and_reraised():
    try:
        raise eg()
    except* ValueError:
        raise
    except* TypeError:
        raise OSError("new")

print("raised_and_reraised")
run(raised_and_reraised)

# a handler raising a group
def raise_group():
    try:
        raise ExceptionGroup("eg", [ValueError(1)])
    except* ValueError:
        raise ExceptionGroup("other", [OSError(2)])

print("raise_group")
run(raise_group)

# except* ExceptionGroup / non exception classes are errors
def catch_group():
    try:
        raise eg()
    except* ExceptionGroup:
        print("not reached")

print("catch_group")
run(catch_group)

def catch_group_tuple():
    try:
        raise ValueError
    except* (ValueError, BaseExceptionGroup):
        print("not reached")

print("catch_group_tuple")
run(catch_group_tuple)

def catch_int():
    try:
        raise ValueError
    except* int:
        print("not reached")

print("catch_int")
run(catch_int)

# the types are only evaluated when the body raises
def lazy():
    try:
        print("body")
    except* undefined_name:
        print("not reached")

print("lazy")
run(lazy)

# else and finally
def else_finally(fail):
    try:
        if fail:
            raise ExceptionGroup("eg", [ValueError(1), TypeError(2)])
        print("body ok")
    except* ValueError:
        print("value")
    else:
        print("else")
    finally:
        print("finally")

print("else_finally")
run(lambda: else_finally(False))
run(lambda: else_finally(True))

# the name is unbound at the end of the handler
def unbind():
    e = "before"
    try:
        raise ValueError
    except* ValueError as e:
        pass
    try:
        print(e)
    except UnboundLocalError as err:
        print("unbound:", err)

print("unbind")
run(unbind)

# loops inside a handler can break and continue
def loops():
    try:
        raise ExceptionGroup("eg", [ValueError(1), ValueError(2)])
    except* ValueError as e:
        for x in e.exceptions:
            if x.args[0] == 1:
                continue
            print("loop", x)
            break
        while True:
            break

print("loops")
run(loops)

# a nested try inside a handler and around except*
def nested_try():
    try:
        try:
            raise eg()
        except* ValueError as e:
            try:
                raise KeyError("inner")
            except KeyError:
                print("inner handled")
            print("values", len(e.exceptions))
    except* TypeError as e:
        print("outer type", repr(e))
    except* KeyError as e:
        print("outer key", repr(e))

print("nested_try")
run(nested_try)

# the exceptions of a function call, a generator, a return after the try
def thrower(n):
    if n:
        raise ExceptionGroup("thrown", [ValueError(n)])
    return "fine"

def in_function(n):
    try:
        r = thrower(n)
    except* ValueError as e:
        r = "handled " + str(e.exceptions[0])
    return r

print("in_function")
print(in_function(0), in_function(5))

def gen():
    for i in range(3):
        try:
            if i == 1:
                raise ValueError(i)
            yield i
        except* ValueError:
            yield "caught"

print("generator", list(gen()))

# the exception group can be caught with a plain except afterwards
try:
    try:
        raise ExceptionGroup("eg", [ValueError(1), TypeError(2)])
    except* ValueError:
        pass
except ExceptionGroup as e:
    print("caught leftover", repr(e), e.exceptions)

# split is called on subclasses
class MyGroup(ExceptionGroup):
    def derive(self, excs):
        return MyGroup(self.message.upper(), excs)

try:
    try:
        raise MyGroup("mine", [ValueError(1), TypeError(2)])
    except* ValueError as e:
        print("mine", repr(e))
except MyGroup as e:
    print("leftover", repr(e))
