# `a and b`: the second operand is a branch of its own, never run when a is false
def check(flag):
    if flag and flag > 0:
        return "yes"
    return "no"


print(check(0))
