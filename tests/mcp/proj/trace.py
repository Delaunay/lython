# the module of the usage tracing tools of `lython mcp` (find_definition, find_references,
# callers, callees, call_paths, unused): a small module with a call chain, a method that calls it
# and a definition nothing refers to.
#
# It imports nothing: the fixture of tests/mcp/proj is read by two servers (the `lython_mcp` ctest
# and this one), and the walk of the root of the `diagnostics` tool reads the files of the root as
# modules of the workspace and not as the ones of the package they sit in, so an import of a file
# of the root is a ModuleNotFoundError of that analysis. A module that imports nothing keeps the
# fixture at its two records however many files it holds, and the answers of the usage tracing
# tools stay the ones of the call chain alone.
#
# The names of the module are the ones the tools answer for: `target`, `middle`, `start`, `Box`,
# `Box.open` and `never_used`.


def target(a, b=1):
    return a + b


def middle():
    target(1)


def start():
    middle()


class Box:
    def open(self):
        middle()


def never_used():
    return 1