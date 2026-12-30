# a thread of the run (`lython rvm --coverage`, the threads part of the ticket): the main VM and
# the thread both run this file -- the thread recompiles it as `__mp_main__` -- and both record
# into the one Coverage of the run, so the report holds the lines of the two VMs merged by line
# and by branch. The argument of the call is not a constant (`sys.argv`), so the call is not
# folded away at compile time and the body of `worker` really runs in both of them
import sys
import threads


def worker(n):
    total = 0
    for i in range(n):
        total += i
    if total > 0:
        return total
    return -total


def main():
    return worker(len(sys.argv))


if __name__ == "__main__":
    thread = threads.Thread(main)
    thread.start()
    print(thread.join())
    print(main())