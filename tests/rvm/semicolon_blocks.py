# `;` separated statements inside indented blocks and at the top level


def f():
    "doc"; return 1


def g(x):
    y = x * 2; z = y + 1; return z  # a comment


class A:
    "class doc"; x = 1; y = 2

    def m(self):
        a = self.x; b = self.y; return a + b


a = 1; b = 2; c = a + b
print(f(), g(3), A.x, A.y, A().m(), c)

total = 0
for i in range(4):
    total += i; total *= 2
print(total)

n = 0
while True:
    n += 1; 
    if n > 3:
        print("break at", n); break

if c == 3:
    print("three"); print("still three")
else:
    print("not three"); print("still not three")


def early(v):
    if v:
        return "early"; print("unreachable")
    return "late"


print(early(1), early(0))
