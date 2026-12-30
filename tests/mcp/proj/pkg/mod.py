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


VALUE = 1