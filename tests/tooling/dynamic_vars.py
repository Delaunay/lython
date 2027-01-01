# a module that reads the attributes of an object through its dict (`vars`): nothing of it is
# reported as unused
def never_called():
    return 1


def write_namespace(obj):
    return vars(obj)