# two VMs sharing one coverage (tests/rvm_coverage_test.cpp): the same file compiled twice, the
# two recordings merged by (line, ordinal). The loop of `helper` runs in both VMs and the `if`
# takes the other side in the second one: one branch, both of its sides taken, nothing partial.
# The argument of the call is not a constant (`sys.argv`), so the call is not folded away at
# compile time and the body of `helper` really runs. `len(sys.argv)` is 2 with the argument of
# the first VM and 0 without the one of the second, so the two sides of the `if` are taken
import sys


def helper(n):
    total = 0
    for i in range(3):
        total += i
    if n > 0:
        return total
    return -total


print(helper(len(sys.argv)))