# glob: CPython's module, on a temporary directory
import glob
import os
import tempfile

with tempfile.TemporaryDirectory() as root:
    for rel in ["a.py", "b.py", "c.txt", ".hidden.py", "sub/d.py", "sub/e.txt", "sub/deep/f.py",
                "other/g.py", "x[1].py"]:
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(rel)

    def show(pattern, **kwargs):
        found = glob.glob(pattern, root_dir=root, **kwargs)
        print(pattern, kwargs, sorted(found))

    show("*.py")
    show("*")
    show("*", include_hidden=True)
    show("*/*.py")
    show("**/*.py", recursive=True)
    show("**", recursive=True)
    show("sub/**/", recursive=True)
    show("?.txt")
    show("[ab].py")
    show("x[[]1].py")
    show(glob.escape("x[1].py"))
    show("nothing*")
    show("sub")
    show("sub/")
    print(sorted(os.path.relpath(p, root) for p in glob.glob(os.path.join(root, "*", "*.py"))))
    print(sorted(os.path.relpath(p, root) for p in glob.iglob(os.path.join(glob.escape(root), "**", "*.txt"), recursive=True)))
    print(glob.has_magic("a*"), glob.has_magic("abc"), glob.escape("a?b*c[d]"))
    print(sorted(glob.glob1(root, "*.txt")), glob.glob0(root, "a.py"))
