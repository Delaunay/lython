# a module the `unused` query reads the names of `__all__` out of: the tuple form, an imported one
__all__ = ("exported_m",)


def exported_m():
    return 1


def dead_m():
    return 2