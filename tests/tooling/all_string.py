# a module the `unused` query reads the names of `__all__` out of: a string here
__all__ = "exported_s"


def exported_s():
    return 1


def dead_s():
    return 2