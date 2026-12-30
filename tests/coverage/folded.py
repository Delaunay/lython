# the branches the constant folding removes leave no TEST in the compiled code: they are folded,
# never missed. `DEBUG` is a module constant, so `if DEBUG:` folds to `if False:` before the code
# is compiled, and the `if` statements below are gone from the compiled code altogether. The
# argument of the last call is not a constant, so `answer()` really runs
import sys

DEBUG = False


def answer():
    if DEBUG:
        return "debug"
    if False:
        return "never"
    if 0:
        return "never"
    return "answer"


print(answer(), len(sys.argv))