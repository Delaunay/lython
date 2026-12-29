# a thread runs in its own VM: the report holds the lines of both VMs (threads.cpp)
import threads


def worker(n):
    if n > 0:
        return n * 2
    return 0


def main():
    t = threads.spawn(worker, 2)
    return t.join()


print(main())
