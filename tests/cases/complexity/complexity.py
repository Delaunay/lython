# > one function per construct, with the expected complexity
# >> code::
def plain():
    x = 1
    return x


def single_if():
    if x:
        pass


def if_else():
    if x:
        pass
    else:
        pass


def if_elif_else():
    if x:
        pass
    elif y:
        pass
    elif z:
        pass
    else:
        pass


def while_loop():
    while x:
        pass


def while_else():
    while x:
        pass
    else:
        pass


def for_loop():
    for i in range(10):
        pass


def for_else():
    for i in range(10):
        pass
    else:
        pass


def nested_loops():
    for i in range(10):
        while x:
            for j in range(10):
                pass


def try_except():
    try:
        pass
    except ValueError:
        pass


def try_two_handlers():
    try:
        pass
    except ValueError:
        pass
    except TypeError:
        pass


def try_else_finally():
    try:
        pass
    except ValueError:
        pass
    else:
        pass
    finally:
        pass


def match_case():
    match x:
        case 1:
            pass
        case 2:
            pass


def match_guard():
    match x:
        case 1 if x:
            pass


def match_wildcard():
    match x:
        case 1:
            pass
        case _:
            pass


def and_or():
    if x and y:
        pass


def and_or_three():
    if x and y or z:
        pass


def conditional_expression():
    return a if x else b


def comprehension():
    return [i for i in range(10)]


def comprehension_if():
    return [i for i in range(10) if i]


def comprehension_two_gens():
    return [i for i in range(10) for j in range(10)]


def comprehension_ifs():
    return [i for i in range(10) if i if i > 1]


def dict_comprehension():
    return {i: i for i in range(10)}


def set_comprehension():
    return {i for i in range(10)}


def generator_expression():
    return (i for i in range(10))


def assertion():
    assert x


def with_statement():
    with open("f") as f:
        pass


def everything():
    if x and y:
        for i in range(10):
            try:
                pass
            except ValueError:
                pass
    return i if x else 0


class C:
    def method(self):
        if x:
            pass

    def nested_outer(self):
        def nested_inner():
            while x:
                pass
        return nested_inner


def outer():
    def inner():
        if x:
            pass
    return inner


f = lambda: 1
g = lambda x: x if x else 0