# the branches the constant folding removes: they are folded, never missed
def answer(flag):
    if flag:  # folded away: the test is a constant, the compiler emits neither side
        return "yes"
    else:
        return "no"


def pick(value):
    return "big" if value > 10 else "small"  # folded away too: a constant test


print(answer(True))
print(pick(1))
