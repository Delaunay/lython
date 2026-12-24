class C:
    print(1)
x = 2
print(x)


class Ctx:
    def __enter__(self):
        return 5

    def __exit__(self, *args):
        return False


class D:
    "doc"
    print("in D")
    a = 1
    a += 1
    if a > 1:
        big = True
    else:
        big = False
    for i in range(3):
        a += i
    while a < 10:
        a += 1
    try:
        raise ValueError("v")
    except ValueError as e:
        msg = str(e)
    finally:
        done = True
    with Ctx() as cm:
        got = cm
    tmp = 3
    del tmp
    import math
    from math import sqrt
    assert a == 10
    pass
    lst = [j * 2 for j in range(3)]
    b, *c = [1, 2, 3]
    total: int = 4
    (lambda: None)()
    a if a else a
    [1, 2]
    def m(self):
        return self.a


print(D.__doc__, D.a, D.big, D.i, D.msg, D.done, D.got, hasattr(D, "tmp"))
print(D.math.pi > 3, D.sqrt(16), D.lst, D.b, D.c, D.total, D().m())
print([k for k in D.__dict__ if not k.startswith("__")])


def f():
    class E:
        print("in E")
        for k in range(2):
            print(k)
        y = 1
    return E


print(f().y)


class G:
    match 3:
        case 3:
            r = "three"
        case _:
            r = "other"
    global gx
    gx = 7


print(G.r, gx, hasattr(G, "gx"))


class H: print("inline")


class I:
    class J:
        print("nested")
        1 + 2
    print(J.__name__)


class K:
    print("last")
