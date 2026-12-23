# implicit concatenation of adjacent string literals
a = "a" "b" 'c'
print(a, len(a))
b = b"x" b'y' rb"\d"
print(b, len(b))
x = 7
c = "x=" f"{x}" ' ' rf"{x}\n" "\t|"
print(repr(c))
d = ("multi"
     "line"
     f" {x * 2:>4}")
print(d)
e = f"{x}" f"{x!r}" "" f""
print(e)
print("joined" "call", sep="-")
match "ab":
    case "a" "b":
        print("matched")
    case _:
        print("no match")
