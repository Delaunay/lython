def read_before():
    print(x)
    x = 1

def read_after_del():
    x = 1
    del x
    print(x)

def maybe_bound(c):
    if c:
        y = 1
    return y

for fn in (read_before, read_after_del):
    try:
        fn()
    except UnboundLocalError as e:
        print("UnboundLocalError", e)
    except NameError as e:
        print("NameError", e)
try:
    maybe_bound(False)
except UnboundLocalError as e:
    print("UnboundLocalError", e)
print(maybe_bound(True))

def run(fn, *args):
    try:
        print(fn.__name__, fn(*args))
    except UnboundLocalError as e:
        print(fn.__name__, "UnboundLocalError", e)
    except NameError as e:
        print(fn.__name__, "NameError", e)

def loop_del(n):
    x = 1
    i = 0
    while i < n:
        r = x
        del x
        i += 1
    return r

def for_empty(items):
    for v in items:
        pass
    return v

def for_ok(items):
    for v in items:
        pass
    return v

def try_assign():
    try:
        raise ValueError()
        z = 1
    except ValueError:
        pass
    return z

def try_ok():
    try:
        z = 1
    except ValueError:
        z = 2
    return z

def aug():
    k += 1
    return k

def del_unbound():
    del q
    return 0

def closure():
    def inner():
        return w
    r = inner()
    w = 1
    return r

def nonlocal_ok():
    a = 0
    def inner():
        nonlocal a
        a = 5
    inner()
    return a

def branches(c):
    if c == 0:
        t = "zero"
    elif c == 1:
        t = "one"
    else:
        t = "many"
    return t

def branches_missing(c):
    if c == 0:
        t = "zero"
    elif c == 1:
        pass
    else:
        t = "many"
    return t

def gen():
    yield 1
    yield u

def use_gen():
    return list(gen())

def while_else(n):
    while n > 0:
        n -= 1
        m = n
    else:
        pass
    return m

run(loop_del, 1)
run(loop_del, 2)
run(for_empty, [])
run(for_ok, [1, 2])
run(try_assign)
run(try_ok)
run(aug)
run(del_unbound)
run(closure)
run(nonlocal_ok)
run(branches, 0)
run(branches, 5)
run(branches_missing, 0)
run(branches_missing, 1)
run(use_gen)
run(while_else, 0)
run(while_else, 3)
