# the same program with and without -O (`lython rvm -O`, python's -O): the asserts are left out
# and __debug__ is false, so the `if __debug__:` block below is gone from the compiled code
import sys


def side_effect():
    print("side effect ran")
    return False


assert 1 == 1, "never"
assert side_effect(), "side effect"

if __debug__:
    print("debug block")

print(__debug__, sys.flags.optimize, sys.flags.debug)