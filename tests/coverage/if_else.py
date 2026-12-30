# one side of the `if` runs, the other one never: the branch is partial. The argument of the call
# is not a constant (`sys.argv`), so the call is not folded away at compile time and the body of
# the function really runs
import sys


def classify(n):
    if n > 0:
        return "positive"
    return "not positive"


# the argument of the call is not a constant (`sys.argv`), so the call is not folded away at
# compile time and the body of `classify` really runs. `len(sys.argv)` is positive for the two
# arguments the test runs it with and zero for one: one VM sees one side of the `if`, two VMs see
# both
print(classify(len(sys.argv)))