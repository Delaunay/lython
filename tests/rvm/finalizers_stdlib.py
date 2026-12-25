# the finalizers of the stdlib: unclosed files are flushed and closed, temporary files and
# directories removed, an exception nobody retrieved is reported, abc caches hold classes weakly
import gc
import io
import os
import sys
import tempfile
import weakref

# an unclosed file is flushed and closed when it is collected
directory = tempfile.mkdtemp()
path = os.path.join(directory, "data.txt")
f = open(path, "w")
f.write("buffered text")
raw = f.buffer.raw
del f
gc.collect()
print(raw.closed)
with open(path) as f:
    print(f.read())
del raw

# temporary files and directories
named = tempfile.NamedTemporaryFile(dir=directory, delete=True)
name = named.name
print(os.path.exists(name))
del named
gc.collect()
print(os.path.exists(name))

tmp = tempfile.TemporaryDirectory(dir=directory)
tmp_name = tmp.name
open(os.path.join(tmp_name, "inside"), "w").close()
print(os.path.isdir(tmp_name))
del tmp
gc.collect()
print(os.path.isdir(tmp_name))
os.remove(path)
os.rmdir(directory)

# abc: the registry and the caches hold the classes weakly
import abc


class Base(abc.ABC):
    pass


def make():
    class Virtual:
        pass

    Base.register(Virtual)
    print(issubclass(Virtual, Base), isinstance(Virtual(), Base))
    return weakref.ref(Virtual)


ref = make()
gc.collect()
print(ref())


class Concrete(Base):
    pass


print(issubclass(Concrete, Base), Base.__subclasses__() == [Concrete])

# asyncio: an exception nobody retrieved is reported
import asyncio


async def failing():
    raise ValueError("never retrieved")


async def main():
    task = asyncio.ensure_future(failing())
    await asyncio.sleep(0)
    await asyncio.sleep(0)
    print(task.done())


err = io.StringIO()
sys.stderr = err
asyncio.run(main())
gc.collect()
sys.stderr = sys.__stderr__
lines = err.getvalue().splitlines()
print(lines[0])
print(lines[-1])
