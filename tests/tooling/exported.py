# a module whose `__all__` is written in the form the index reads out of the module: the names it
# exports are the names it binds (`kept = "kept"`, `__all__ = ("kept",)`), and nothing refers to
# them. `dropped` is not in `__all__` and nothing refers to it either
__all__ = ("kept",)

kept = "kept"


def dropped():
    return 1