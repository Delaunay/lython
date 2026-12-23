# except E as e: e is unbound at the end of the handler
try:
    raise ValueError("x")
except ValueError as e:
    print("caught", e)
try:
    print(e)
except NameError as err:
    print("NameError", err)


def f():
    e = 1
    try:
        raise KeyError("k")
    except KeyError as e:
        pass
    try:
        return e
    except UnboundLocalError as err:
        return "unbound"


print(f())


def g():
    for i in range(2):
        try:
            raise ValueError(i)
        except ValueError as e:
            if i == 0:
                continue
            return str(e)


print(g())
