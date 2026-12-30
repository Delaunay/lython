# a thread runs in its own VM: the report holds the lines of both VMs (threads.cpp, the merge is
# by source line). The expected output is the program's own (tests/rvm_coverage_test.cpp)
import threads


def worker(n):
    if n > 0:
        return n * 2
    return 0


def main():
    return threads.spawn(worker, 2).join()


print(main())
