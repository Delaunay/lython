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


def use():
    # `type_of` reads two names of this body: the name of the call (`top`, a use of the function the
    # module defines, so it has no qualified name) and the name passed to it (`v`, a local of the
    # function: its type is the type of the parameter it is passed to, and it is not a symbol of the
    # module). An argument that is a literal is a Constant, not a name of the file; an argument that
    # is a name is one, and `type_of` answers it
    v: int = 1
    top(v)
    return 1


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