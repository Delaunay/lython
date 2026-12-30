# a module the queries read through an alias (`alias = mod.k`): the names it exports and the one
# it is called through
__all__ = ("kept",)


def kept():
    return 1


def dropped():
    return 2


def k():
    return 3