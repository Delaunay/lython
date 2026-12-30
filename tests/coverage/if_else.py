# one side of the `if` runs, the other one never: the branch is partial
def classify(n):
    if n > 0:
        return "positive"
    return "not positive"


print(classify(1))
