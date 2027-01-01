# a module the `unused` query reads the names of `__all__` out of: the list form here
__all__ = ["exported_l"]


def exported_l():
    return 1


def dead_l():
    return 2