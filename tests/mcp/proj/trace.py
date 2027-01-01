# the fixture of the usage tracing tools of `lython mcp` (find_definition, find_references,
# callers, callees, call_paths, unused): a small module with a call chain, a method that calls it
# and a definition nothing refers to.
#
# The names of the module are the ones the tools answer for: `target`, `middle`, `start`, `Box`,
# `Box.open`, `clean` and `never_used`.
import clean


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