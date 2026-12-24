# Compound statements with their body on the same line as the `:`


def f(): return 3
def g(x): y = x * 2; return y + 1
def h(): "doc"; return 7


class A: pass
class B: x = 1; y = 2
class C(B): z = 3  # a comment


print(f(), g(4), h())
print(B.x, B.y, C.x, C.z)
print(A.__name__)

total = 0
for i in range(5): total += i
else: total += 100
print(total)

n = 3
while n > 0: n -= 1
else: print("done", n)

for v in [1, 2, 3, 4]:
    if v == 1: print("one")
    elif v == 2: print("two"); print("still two")
    elif v == 3: pass
    else: print("other", v)


class Ctx:
    def __enter__(self): print("enter"); return self
    def __exit__(self, *args): print("exit"); return False


with Ctx() as c: print("inside")

try: raise ValueError("bad")
except ValueError as e: print("caught", e)
else: print("no error")
finally: print("finally")

try: x = 1
except Exception: print("unreachable")
else: print("else", x)
finally: print("finally 2")


def kind(v):
    match v:
        case 0: return "zero"
        case [a, b]: return "pair " + str(a + b)
        case _: s = "other"; return s


print(kind(0), kind([1, 2]), kind(5))


def nested(a):
    if a: return "yes"
    return "no"


print(nested(1), nested(0))
