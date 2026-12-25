# UnboundLocalError exactly when python raises it: the definite assignment analysis follows
# the returns, raises, breaks of loops, the else / handler / finally clauses of a try


def run(label, fn, *args):
    try:
        print(label, "->", fn(*args))
    except UnboundLocalError as e:
        print(label, "UnboundLocalError:", e)


def after_return(c):
    if c:
        x = 1
    else:
        return "early"
    return x


def after_raise(c):
    try:
        if c:
            y = 2
        else:
            raise ValueError
        return y
    except ValueError:
        return "raised"


def loop_break(n):
    for i in range(n):
        if i == 2:
            z = i
            break
    else:
        z = -1
    return z


def loop_no_else(n):
    for i in range(n):
        if i == 2:
            z = i
            break
    return z


def while_true(n):
    while True:
        n -= 1
        if n < 0:
            w = "done"
            break
    return w


def while_cond(n):
    while n > 0:
        n -= 1
        v = n
    return v


def try_else(c):
    try:
        if c:
            raise KeyError
    except KeyError:
        t = "handler"
    else:
        t = "else"
    return t


def try_handler_unbound(c):
    try:
        if c:
            raise KeyError
        t = "body"
    except KeyError:
        pass
    return t


def try_finally(c):
    try:
        f = "body"
    finally:
        g = "finally"
    return f + " " + g


def try_finally_raise(c):
    try:
        try:
            if c:
                raise KeyError
            h = 1
        finally:
            k = 2
    except KeyError:
        return k, "h" in locals()
    return h, k


def with_swallow(c):
    class Swallow:
        def __enter__(self):
            return self

        def __exit__(self, *a):
            return True

    with Swallow():
        if c:
            raise ValueError
        m = "set"
    return m


def deleted_in_loop(n):
    q = 0
    for i in range(n):
        print("q", q)
        del q
        if i == 0:
            q = 1
    return "end"


def continue_loop(n):
    for i in range(n):
        if i % 2:
            continue
        r = i
    return r


def nested_return(c, d):
    if c:
        if d:
            s = "cd"
        else:
            return "c"
    else:
        s = "not c"
    return s


run("after_return", after_return, True)
run("after_return", after_return, False)
run("after_raise", after_raise, True)
run("after_raise", after_raise, False)
run("loop_break", loop_break, 5)
run("loop_break", loop_break, 1)
run("loop_no_else", loop_no_else, 5)
run("loop_no_else", loop_no_else, 1)
run("while_true", while_true, 3)
run("while_cond", while_cond, 2)
run("while_cond", while_cond, 0)
run("try_else", try_else, True)
run("try_else", try_else, False)
run("try_handler_unbound", try_handler_unbound, False)
run("try_handler_unbound", try_handler_unbound, True)
run("try_finally", try_finally, True)
run("try_finally_raise", try_finally_raise, True)
run("try_finally_raise", try_finally_raise, False)
run("with_swallow", with_swallow, False)
run("with_swallow", with_swallow, True)
run("deleted_in_loop", deleted_in_loop, 3)
run("continue_loop", continue_loop, 4)
run("continue_loop", continue_loop, 0)
run("nested_return", nested_return, True, True)
run("nested_return", nested_return, True, False)
run("nested_return", nested_return, False, False)
