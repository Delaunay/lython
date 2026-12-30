# `a and b`: the second operand is a branch of its own, never run when a is false. `flag` is a
# module global, so the chain is not folded away at compile time and the call really runs
flag = False


def check(flag):
    if flag and flag > 0:
        return "yes"
    return "no"


print(check(flag))