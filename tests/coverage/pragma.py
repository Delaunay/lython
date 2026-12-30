# `# pragma: no cover` takes the block out of the report. The argument of the call is not a
# constant, so `kept()` is not folded away at compile time and its body really runs
import sys


def kept():
    return 1


def ignored():  # pragma: no cover
    return 2


class Skipped:  # pragma: no cover
    def method(self):
        return 3


print(kept(), len(sys.argv))