# the fixture of the MCP tools: a package module, so that `outline` and `show` have qualified names
# to work on (`pkg.mod.C.m`). The class holds a variable, a method and a nested class; the module
# holds a function and a variable of its own
class C:
    x = 1

    def m(self, a: int = 2, *args, b, **kw) -> str:
        return "m"

    class Inner:
        def im(self):
            pass


def top(z):
    return z


# the four shapes of python's own signature: the positional only marker, the keyword only one, and
# the two together (`outline` writes them as their own elements of the signature)
def posonly(a, /, b):
    return a


def only(a, /):
    return a


def kwonly(*, b):
    return b


def both(a, /, *, b):
    return a


VALUE = 1