# the line of a branch is the line of its test: a `while` whose test is lowered (a compare), an
# `elif` whose test is lowered and one that is not. With one argument, coverage.py's
# missing_branches are [8, 9], [14, 15], [16, 17], [22, 23], [24, 26]
import sys


def w(n):
    while n > 10:
        n -= 1
    return n


def e(n):
    if n > 5:
        return 1
    elif n > 50:
        return 2
    return 0


def e2(n):
    if n > 5:
        return 1
    elif n:
        return 2
    return 0


print(w(len(sys.argv)), e(len(sys.argv)), e2(len(sys.argv)))
