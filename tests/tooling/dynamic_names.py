import builtins


builtins.extra = 1


def written():
    return 1


def dynamic():
    exec("x = 1")
    return 1