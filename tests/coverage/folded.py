# the branch the constant folding removes: it is folded, never missed
def answer(flag):
    if flag:
        return "yes"
    else:
        return "no"


print(answer(True))
