# Literals: string escapes, raw strings, f-strings, numbers, dict unpacking, try/finally


def escapes():
    s = "a\nb"
    print(len(s), repr(s))
    print(repr('it\'s "quoted"'), repr("tab\tend"), repr("back\\slash"))
    print(repr("\x41é\101"), len("é"))
    print(repr(r"\d+\n"), len(r"\n"))
    print("""triple "quoted" \
continued""")


def fstrings():
    name = "q"
    width = 6
    value = 3.14159
    print(f"{name!r}|{name!s:>4}|{name!a}")
    print(f"{value:{width}.2f}|{value:{width}}|")
    print(f"{{braces}} \t {name}")
    print(f"{'nested'!r:>10}")


def numbers():
    print(1e20, 1.5e-05, 1e16, 1e15, 0.0001, 2.5E3)
    print(0xff, 0o17, 0b101, 1_000_000)
    print(3000000000, 3000000000 * 2, 9223372036854775807)


def dicts():
    a = {"x": 1}
    b = {"y": 2}
    print({**a, **b})
    print({"z": 0, **a, "w": 3, **b})


def finally_only():
    try:
        return "body"
    finally:
        print("finally runs")


escapes()
fstrings()
numbers()
dicts()
print(finally_only())
