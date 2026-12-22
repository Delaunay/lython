s = "Hello, World"
print(s.lower(), s.upper(), len(s), s[0], s[-1], s[1:5], s[::-1], s[::2])
print(s.split(", "), "a b  c".split(), "a,b,,c".split(","), "x".join(["1", "2", "3"]))
print(s.replace("l", "L"), s.find("World"), s.find("z"), s.startswith("Hell"), s.endswith(("x", "ld")))
print("  pad  ".strip(), "xxhixx".strip("x"), "  a".lstrip(), "b  ".rstrip() + "|")
print("abc" * 3, "a" + "b", "b" in "abc", "z" not in "abc", "abc".index("c"), "banana".count("a"))
print("%d items cost %.2f (%s) %5s|%-5s| %x %r" % (3, 2.5, "ok", "r", "l", 255, "q"))
print("{} and {}".format(1, 2), "{1}{0}".format("a", "b"), "{name}!".format(name="bob"), "{:>6.2f}".format(3.14159))
name = "lython"
version = 3
line = f"{name} v{version} {version * 2} {3.14159:.3f} {42:08d} {'left':<8}| {1234567:,}"
print(line)
million = 1000000.0
line = f"{255:x} {255:#x} {5:b} {0.25:%} {million:e} {12.5:g}"
print(line)
print(str(1), str(1.5), str([1, "a"]), repr("it's"), repr('say "hi"'), str(None))
newline = chr(10)
print(repr("line" + newline), len(newline))
print("é".upper(), len("héllo"), "héllo"[1], "héllo"[::-1])
print("Hello".center(11, "*"), "7".zfill(3), "-5".zfill(4), "ab".ljust(4, ".") + "|", "ab".rjust(4))
print("a-b-c".partition("-"), "a1".isalnum(), "12".isdigit(), " ".isspace(), "Ab".isupper(), "title case".title())
print(("one" + newline + "two" + newline).splitlines(), "a,b,c".rsplit(",", 1), "capitalize".capitalize())
for ch in "abc":
    print(ch, end=" ")
print()
print(sorted("dcba"), list("xyz"), str().join(reversed("abc")))
print("x=%(x)s y=%(y)d" % {"x": "X", "y": 7}, "%%", "%c" % 65)
