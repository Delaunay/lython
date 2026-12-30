# the branches the constant folding removes leave no TEST in the compiled code: they are folded,
# never missed
DEBUG = False


def answer():
    if DEBUG:
        return "debug"
    return "answer"


print(answer())
