# one side of the `if` runs, the other one never: the branch is partial. The argument of the call
# is not a constant (`sys.argv`), so the call is not folded away at compile time and the body of
# the function really runs
import sys


def classify(n):
    if n > 1:
        return "positive"
    return "not positive"


# `len(sys.argv)` is 2 for the two arguments the test runs it with (the body of the `if`) and 1
# with none (the other side)
print(classify(len(sys.argv)))