# print(file=): python file objects get a write per piece, sys.stdout can be replaced
import sys


class Recorder:
    def __init__(self):
        self.parts = []

    def write(self, text):
        self.parts.append(text)
        return len(text)

    def flush(self):
        self.parts.append("<flush>")


r = Recorder()
print("a", 1, [2], file=r)
print(r.parts)
r.parts.clear()
print("x", "y", sep="--", end="!\n", file=r, flush=True)
print(r.parts)
r.parts.clear()
print(file=r)
print(r.parts)

# file=None and file=sys.stdout print to sys.stdout
print("none", file=None)
print("stdout", file=sys.stdout, flush=True)

# print uses the current sys.stdout
saved = sys.stdout
sys.stdout = r
r.parts.clear()
print("captured", 42)
sys.stdout = saved
print(r.parts)

# sys.stdout = None: print does nothing
sys.stdout = None
print("lost")
sys.stdout = saved
print("back")

# errors
try:
    print("x", file=3)
except AttributeError as e:
    print(e)
try:
    print("x", sep=3)
except TypeError as e:
    print(e)
try:
    print("x", end=[])
except TypeError as e:
    print(e)


class NoFlush:
    def write(self, text):
        pass


try:
    print("x", file=NoFlush(), flush=True)
except AttributeError as e:
    print(e)


# the str of the objects is taken between the writes
class Loud:
    def __str__(self):
        r.parts.append("<str>")
        return "loud"


r.parts.clear()
print(Loud(), Loud(), file=r)
print(r.parts)
