# fnmatch: CPython's module (shell patterns translated to regular expressions)
import fnmatch

names = ["a.py", "b.txt", "C.PY", "data1.csv", "data22.csv", ".hidden", "x[1].py", "dir/sub.py"]
for pattern in ["*.py", "*.PY", "data?.csv", "data*.csv", "[ab].*", "[!ab]*", "*[0-9].csv",
                "x[[]1].py", "*/*.py", "*", ".*", "[a-c].py", "*.[pt][yx]*"]:
    print(pattern, fnmatch.filter(names, pattern),
          [fnmatch.fnmatchcase(n, pattern) for n in names])

print(fnmatch.fnmatch("FILE.TXT", "*.txt"), fnmatch.fnmatchcase("FILE.TXT", "*.txt"))
for pattern in ["*.py", "?", "[abc]", "[!abc]", "[a-z]*", "a*b*c", "[]]", "[!]]", "[", "a[b", "**",
                "a.b", "[a-]", "[\\]x]", "x+y(z)"]:
    print(repr(pattern), fnmatch.translate(pattern))
