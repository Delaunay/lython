# the function is never called: its lines and its branches are missed. The argument of the call is
# not a constant, so `used()` is not folded away at compile time
import sys


def used():
    return 1


def unused():
    total = 0
    for i in range(3):
        total += i
    return total


print(used(), len(sys.argv))