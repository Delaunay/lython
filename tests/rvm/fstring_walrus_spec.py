# a `:=` at the top level of a replacement field is a format spec starting with `=`
x = 5
w = 6
print(f"{x=:=^10}|{x:=^10}|{x!r:=>4}|{x:=}|")
print(f"{x + 1:=<{w}}|{x if x else 0:=^5}|")
# inside brackets it is a walrus
print(f"{(y:=3)}|{[z:=2]}|{y + z}")
print(f"{(lambda: 7)()}|{(lambda a: a * 2)(x)}")
