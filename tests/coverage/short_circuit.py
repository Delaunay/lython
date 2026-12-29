# `a and b`: the second operand never runs when a is false
def check(flag):
    if flag and flag > 0:
        return "yes"
    return "no"


print(check(1))
print(check(0))
