# a thread runs in its own VM (src/rvm/threads.cpp): the report holds the lines of both VMs, the
# merge is by source line (the thread recompiles the main module, its pcs are not the ones of this
# VM). The expected report is tests/coverage/threads_merge.txt
#
# the target is found by name in the new VM (`source=` gives it the code of the main module): a
# function of the main module run by `lython rvm` is not (see the review note of the ticket)
import threads


def worker(n):
    if n > 0:
        return n * 2
    return 0


source = "def worker(n):\n    if n > 0:\n        return n * 2\n    return 0\n"
t = threads.Thread("worker", source=source, args=[2])
t.start()
print(t.join())