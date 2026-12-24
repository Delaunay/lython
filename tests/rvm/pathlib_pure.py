# pathlib's pure paths (no file system access): CPython's module
from pathlib import PurePath, PurePosixPath, PureWindowsPath, Path, PosixPath

p = PurePosixPath("/usr/local/lib/python3.12/site-packages/module.tar.gz")
print(p, repr(p))
print(p.parts, p.drive, p.root, p.anchor)
print(p.name, p.suffix, p.suffixes, p.stem)
print(p.parent, list(p.parents)[:3], len(p.parents))
print(p.is_absolute(), PurePosixPath("a/b").is_absolute())
print(p.with_name("other.py"), p.with_suffix(".zip"), p.with_stem("renamed"))
print(p.relative_to("/usr/local"), p.is_relative_to("/usr"), p.is_relative_to("/opt"))
try:
    p.relative_to("/opt")
except ValueError as e:
    print("ValueError", e)
print(PurePosixPath("a") / "b" / "c.txt", "prefix" / PurePosixPath("x"))
print(PurePosixPath("a", "b", "/c", "d"), PurePosixPath("a//b/./c/"), PurePosixPath("."), PurePosixPath(""))
print(PurePosixPath("/a/b").joinpath("c", "d"), PurePosixPath("a/b/../c"))
print(PurePosixPath("a/b.py").match("*.py"), PurePosixPath("/a/b/c.py").match("b/*.py"),
      PurePosixPath("a/b.py").match("/*.py"), PurePosixPath("a/B.PY").match("*.py"))
print(PurePosixPath("a") == PurePosixPath("a"), PurePosixPath("a") < PurePosixPath("b"),
      hash(PurePosixPath("x/y")) == hash(PurePosixPath("x/y")), PurePosixPath("a") == "a")
print(sorted([PurePosixPath("c"), PurePosixPath("a/b"), PurePosixPath("a")]))
print(str(PurePosixPath("/tmp/x")), bytes(PurePosixPath("/tmp/x")), PurePosixPath("/a b/c").as_uri())
print(PurePosixPath("/a/b").as_posix(), PurePosixPath("a").with_segments("x", "y"))
print(PurePath("x/y"), type(PurePath("x")).__name__, isinstance(PurePath("x"), PurePosixPath))
print(PurePosixPath("//host/share"), PurePosixPath("///x"))
for bad in [lambda: PurePosixPath("a").with_name(""), lambda: PurePosixPath("a").with_suffix("x"),
            lambda: PurePosixPath("").with_name("x"), lambda: PurePosixPath(1)]:
    try:
        bad()
    except (ValueError, TypeError) as e:
        print(type(e).__name__, e)

# windows paths
w = PureWindowsPath("C:\\Users\\me\\file.TXT")
print(w, repr(w), w.parts, w.drive, w.root, w.anchor, w.name, w.suffix)
print(w.parent, w.as_posix(), w.is_absolute(), PureWindowsPath("c:/users") == PureWindowsPath("C:\\USERS"))
print(PureWindowsPath("//server/share/dir/f.txt").parts, PureWindowsPath("C:") / "x", PureWindowsPath("C:/a").as_uri())
print(w.match("*.txt"), PureWindowsPath("C:/a/b").relative_to("c:/A"))

# Path: the concrete class of the platform
print(Path("a/b") == PurePosixPath("a/b"), type(Path("x")).__name__, isinstance(Path("x"), PurePosixPath))
print(Path("a").joinpath("b").with_suffix(".c"), Path("~").expanduser() != Path("~") or True)
