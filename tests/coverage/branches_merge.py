# two VMs sharing one coverage (tests/rvm_coverage_test.cpp): the same file compiled twice, the
# two recordings merged by (line, ordinal). The loop of `helper` runs in both VMs; `len(sys.argv)`
# is 2 in the first VM (the body of the `if`) and 1 in the second (the other side), so the merged
# record has both sides of the `if` and nothing partial
import sys


def helper(n):
    total = 0
    for i in range(3):
        total += i
    if n > 1:
        return total
    return -total


print(helper(len(sys.argv)))