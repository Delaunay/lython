# tempfile: CPython's module (the files are made on the disk: FileRead / FileWrite)
import os
import tempfile

base = tempfile.gettempdir()
print(isinstance(base, str), os.path.isdir(base), tempfile.gettempdirb() == os.fsencode(base))
print(tempfile.gettempprefix(), tempfile.template)

# mkdtemp / mkstemp
d = tempfile.mkdtemp(prefix="lython-", suffix=".dir")
name = os.path.basename(d)
print(os.path.isdir(d), name.startswith("lython-"), name.endswith(".dir"), os.path.dirname(d) == base)
fd, path = tempfile.mkstemp(suffix=".txt", dir=d, text=True)
os.write(fd, b"mkstemp data")
os.close(fd)
with open(path) as f:
    print(f.read(), os.path.dirname(path) == d, path.endswith(".txt"))
os.remove(path)
fd, path = tempfile.mkstemp(prefix=b"bytes-", dir=os.fsencode(d))
os.close(fd)
print(type(path).__name__, os.path.basename(path).startswith(b"bytes-"))
os.remove(path)
print(tempfile.mktemp(dir=d).startswith(d))

# NamedTemporaryFile: removed when closed
with tempfile.NamedTemporaryFile(mode="w+", dir=d, suffix=".log") as f:
    f.write("hello\n")
    f.seek(0)
    print(repr(f.read()), os.path.exists(f.name), f.name.endswith(".log"), f.mode)
    named = f.name
print(os.path.exists(named))
f = tempfile.NamedTemporaryFile(dir=d, delete=False)
f.write(b"kept")
f.close()
print(os.path.exists(f.name), open(f.name, "rb").read())
os.unlink(f.name)
with tempfile.NamedTemporaryFile(dir=d, delete_on_close=False) as f:
    f.write(b"x")
    f.close()
    print("closed", os.path.exists(f.name))
print("after with", os.path.exists(f.name))

# TemporaryFile
with tempfile.TemporaryFile(mode="w+", dir=d) as f:
    f.write("anonymous")
    f.seek(0)
    print(f.read())

# SpooledTemporaryFile
with tempfile.SpooledTemporaryFile(max_size=10, mode="w+", dir=d) as f:
    f.write("short")
    print(f._rolled)
    f.write(" and now longer")
    print(f._rolled)
    f.seek(0)
    print(f.read())

# TemporaryDirectory: removed with its content
with tempfile.TemporaryDirectory(dir=d) as t:
    os.makedirs(os.path.join(t, "sub", "deeper"))
    with open(os.path.join(t, "sub", "file.txt"), "w") as out:
        out.write("x")
    print(os.path.isdir(t), sorted(os.listdir(t)))
print(os.path.exists(t))
t = tempfile.TemporaryDirectory(dir=d, prefix="keep")
print(os.path.isdir(t.name), os.path.basename(t.name).startswith("keep"))
t.cleanup()
print(os.path.exists(t.name))
t.cleanup()
with tempfile.TemporaryDirectory(dir=d, delete=False) as kept:
    pass
print(os.path.isdir(kept))
os.rmdir(kept)

# a hard link (os.link; skipped by the wasm build with tempfile: NODERAWFS has none)
from pathlib import Path
Path(d, "target.txt").write_text("linked")
Path(d, "hard.txt").hardlink_to(Path(d, "target.txt"))
print(Path(d, "hard.txt").read_text(), os.stat(os.path.join(d, "hard.txt")).st_nlink)
os.remove(os.path.join(d, "hard.txt"))
os.remove(os.path.join(d, "target.txt"))

# the directory of the test is empty again
print(os.listdir(d))
os.rmdir(d)
print(os.path.exists(d))
