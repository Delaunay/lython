var = 2

ann: i32 = 2


def fun(a: i32) -> i32:
    return 2


class cls:
    pass


class holder:
    # the attributes sema records on the classes of this module (tests/cases/cases/ImportFrom.py,
    # SEMA_Import_Shared)
    declared: i32 = 0
    other = 0
