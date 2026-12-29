# one side of the `if` runs: the branch is partial
def classify(n):
    if n > 0:
        return "positive"
    else:
        return "not positive"


print(classify(1))
print(classify(-1))
