# atexit: the functions run after the program, the last registered first; unregister; an
# exception is printed on stderr and the next functions still run
import atexit


def hello(name, punctuation="!"):
    print("goodbye", name + punctuation)


def failing():
    raise ValueError("atexit failure")


def never():
    print("never printed")


print(atexit.register(hello, "first") is hello)
atexit.register(hello, "second", punctuation="?")
atexit.register(failing)
atexit.register(never)
atexit.register(never)
atexit.unregister(never)


@atexit.register
def decorated():
    print("decorated")
    # registered while the functions run: it does not run
    atexit.register(print, "registered at exit")


try:
    atexit.register(1)
except TypeError as e:
    print("TypeError:", e)


class Resource:
    def __del__(self):
        print("resource finalized")


# the objects still alive are finalized after the atexit functions
resource = Resource()
print("end of the program")
