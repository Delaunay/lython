# two VMs sharing one coverage (tests/rvm_coverage_test.cpp): the lines of both are reported, the
# merge is by (line, ordinal)
def helper():
    total = 0
    for i in range(3):
        total += i
    return total


print(helper())
