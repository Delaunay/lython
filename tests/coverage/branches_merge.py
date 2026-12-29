# two VMs sharing one coverage: the lines of both are reported (see tests/rvm_coverage_test.cpp)
def main():
    if 1:
        return "one"
    return "other"


def helper():
    total = 0
    for i in range(3):
        total += i
    return total


print(main())
print(helper())
