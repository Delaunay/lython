# a module that writes an attribute the analysis cannot name (`setattr` with a name that is not a
# literal): nothing of it is reported as unused
import sys


def never_called():
    return 1


def write_attribute(name):
    setattr(sys, name, 1)
    return 2