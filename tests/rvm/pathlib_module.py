# pathlib's concrete paths on a temporary directory (FileRead / FileWrite)
import errno
import os
import tempfile
from pathlib import Path

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    print(root.exists(), root.is_dir(), root.is_file(), root.is_absolute())

    # mkdir / touch / write / read
    (root / "pkg" / "sub").mkdir(parents=True)
    try:
        (root / "pkg").mkdir()
    except FileExistsError:
        print("FileExistsError")
    (root / "pkg").mkdir(exist_ok=True)
    try:
        (root / "a" / "b").mkdir()
    except FileNotFoundError:
        print("FileNotFoundError")
    f = root / "pkg" / "module.py"
    print(f.write_text("print('hello')\n"), f.read_text(), f.stat().st_size)
    print(f.write_bytes(b"\x00\x01binary"), f.read_bytes())
    f.write_text("line 1\nline 2\n", encoding="utf-8")
    with f.open() as stream:
        print(stream.readlines())
    with f.open("a") as stream:
        stream.write("line 3\n")
    print(f.read_text().splitlines())
    t = root / "pkg" / "touched.txt"
    t.touch()
    print(t.exists(), t.stat().st_size)
    t.touch()
    try:
        t.touch(exist_ok=False)
    except FileExistsError:
        print("FileExistsError")
    (root / "pkg" / "sub" / "data.json").write_text("{}")
    (root / "top.txt").write_text("top")

    # listing
    rel = lambda paths: sorted(str(p.relative_to(root)) for p in paths)
    print(rel(root.iterdir()))
    print(rel(root.glob("*.txt")), rel(root.glob("**/*.py")), rel(root.rglob("*.json")))
    print(rel(root.glob("pkg/*")), rel(root.glob("*/")), rel(root.rglob("*")))
    walked = []
    for dirpath, dirnames, filenames in root.walk():
        dirnames.sort()
        walked.append((str(dirpath.relative_to(root)), sorted(dirnames), sorted(filenames)))
    print(walked)

    # rename / replace / unlink / rmdir
    moved = t.rename(root / "pkg" / "renamed.txt")
    print(moved.name, t.exists(), moved.exists())
    moved.replace(root / "replaced.txt")
    print((root / "replaced.txt").exists())
    (root / "replaced.txt").unlink()
    (root / "replaced.txt").unlink(missing_ok=True)
    try:
        (root / "replaced.txt").unlink()
    except FileNotFoundError as e:
        print("FileNotFoundError", e.errno == errno.ENOENT)
    empty = root / "empty"
    empty.mkdir()
    empty.rmdir()
    print(empty.exists())

    # chmod, stat, samefile, resolve, absolute, cwd
    f.chmod(0o600)
    # the bits of the owner: Windows has a read-only flag only, the others read 0o66
    print(oct(f.stat().st_mode & 0o700), f.samefile(str(f)), f.samefile(root / "top.txt"))
    print(f.resolve() == f.resolve(strict=True), (root / "pkg" / ".." / "top.txt").resolve() == (root / "top.txt").resolve())
    print(Path("relative").absolute() == Path.cwd() / "relative", Path.cwd().is_absolute())
    print(Path(".").resolve() == Path.cwd().resolve())
    try:
        (root / "missing").resolve(strict=True)
    except FileNotFoundError:
        print("FileNotFoundError")

    # symlinks
    link = root / "link.txt"
    link.symlink_to(root / "top.txt")
    print(link.is_symlink(), link.read_text(), link.readlink() == root / "top.txt", link.lstat().st_size != link.stat().st_size)

    # the kinds of files
    print(root.is_mount(), f.is_socket(), f.is_fifo(), f.is_block_device(), f.is_char_device(), (root / "nothing").is_dir())
    print(os.fspath(root / "x") == os.path.join(tmp, "x"), str(root / "x") == os.path.join(tmp, "x"))
    print(Path(tmp, "pkg").exists(), Path(os.fsencode(tmp).decode()) == root)
print(root.exists())
