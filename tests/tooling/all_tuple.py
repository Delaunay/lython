# a module the `unused` query reads the names of `__all__` out of: the tuple form, the list form and
# the string form, each with a definition nothing refers to. `dead_t` is in none of them and is the
# one definition of the module that is unused
__all__ = ("exported_t",)


def exported_t():
    return 1


def dead_t():
    return 2