# shutil: CPython's module, on a temporary directory
import errno
import os
import shutil
import sys
import stat
import tempfile

root = tempfile.mkdtemp()


def tree(path):
    out = []
    for dirpath, dirnames, filenames in os.walk(path):
        dirnames.sort()
        rel = os.path.relpath(dirpath, path)
        for name in sorted(filenames):
            with open(os.path.join(dirpath, name)) as f:
                out.append((os.path.join(rel, name), f.read()))
    return out


src = os.path.join(root, "src")
os.makedirs(os.path.join(src, "sub", "deep"))
for rel, text in [("a.txt", "alpha"), ("b.py", "print(1)"), ("sub/c.txt", "gamma"), ("sub/deep/d.log", "delta")]:
    with open(os.path.join(src, rel), "w") as f:
        f.write(text)

# copyfile / copy / copy2 / copymode / copystat
print(shutil.copyfile(os.path.join(src, "a.txt"), os.path.join(root, "copy.txt")) == os.path.join(root, "copy.txt"))
print(open(os.path.join(root, "copy.txt")).read())
os.chmod(os.path.join(src, "b.py"), 0o755)
mode = stat.S_IMODE(os.stat(os.path.join(src, "b.py")).st_mode)  # 0o755, 0o666 on Windows (no x bit)
dest = shutil.copy(os.path.join(src, "b.py"), root)
print(os.path.basename(dest), stat.S_IMODE(os.stat(dest).st_mode) == mode)
os.utime(os.path.join(src, "a.txt"), (1000000000, 1234567890))
dest2 = shutil.copy2(os.path.join(src, "a.txt"), os.path.join(root, "copy2.txt"))
print(os.stat(dest2).st_mtime)
shutil.copymode(os.path.join(src, "b.py"), os.path.join(root, "copy.txt"))
print(stat.S_IMODE(os.stat(os.path.join(root, "copy.txt")).st_mode) == mode)
try:
    shutil.copyfile(os.path.join(src, "a.txt"), os.path.join(src, "a.txt"))
except shutil.SameFileError as e:
    print("SameFileError")
try:
    shutil.copyfile(os.path.join(src, "missing"), os.path.join(root, "x"))
except FileNotFoundError as e:
    print("FileNotFoundError", e.errno == errno.ENOENT)

# copyfileobj
import io
out = io.StringIO()
shutil.copyfileobj(io.StringIO("x" * 100000), out, 1000)
print(len(out.getvalue()))

# copytree / ignore_patterns
dst = shutil.copytree(src, os.path.join(root, "dst"))
print(os.path.basename(dst), tree(dst))
dst2 = shutil.copytree(src, os.path.join(root, "dst2"), ignore=shutil.ignore_patterns("*.log", "*.py"))
print(tree(dst2))
try:
    shutil.copytree(src, dst)
except FileExistsError:
    print("FileExistsError")
shutil.copytree(src, dst, dirs_exist_ok=True)

# move: a rename, then across names
moved = shutil.move(os.path.join(root, "dst2"), os.path.join(root, "moved"))
print(os.path.basename(moved), os.path.exists(os.path.join(root, "dst2")), tree(moved))
shutil.move(os.path.join(root, "copy.txt"), os.path.join(root, "moved"))
print(sorted(os.listdir(os.path.join(root, "moved"))))

# rmtree
shutil.rmtree(dst)
print(os.path.exists(dst))
try:
    shutil.rmtree(os.path.join(root, "missing"))
except FileNotFoundError:
    print("FileNotFoundError")
shutil.rmtree(os.path.join(root, "missing"), ignore_errors=True)
errors = []
shutil.rmtree(os.path.join(root, "missing"), onexc=lambda fn, path, exc: errors.append(type(exc).__name__))
print(errors[0])

# which
bindir = os.path.join(root, "bin")
os.mkdir(bindir)
tool = os.path.join(bindir, "mytool")
with open(tool, "w") as f:
    f.write("#!/bin/sh\n")
print(shutil.which("mytool", path=bindir))
if sys.platform == "win32":
    # Windows runs a file by its extension (PATHEXT), it has no execute bit
    # spelled like PATHEXT: which returns the name with the extension of PATHEXT
    os.rename(tool, tool + ".BAT")
    tool += ".BAT"
else:
    os.chmod(tool, 0o755)
print(shutil.which("mytool", path=bindir) == tool, shutil.which("nonexistent-tool", path=bindir))
print(shutil.which(tool) == tool)

# disk_usage, get_terminal_size
usage = shutil.disk_usage(root) if hasattr(os, "statvfs") else None
size = shutil.get_terminal_size((80, 24))
print(size.columns > 0, size.lines > 0, type(size).__name__)
import os
try:
    print(type(os.get_terminal_size(os.open(root, os.O_RDONLY))))
except OSError as e:
    print("OSError", e.errno == errno.ENOTTY)

shutil.rmtree(root)
print(os.path.exists(root))
