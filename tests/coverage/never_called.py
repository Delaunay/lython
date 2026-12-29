# the function is never called: its lines are missed
def used():
    return 1


def unused():
    total = 0
    for i in range(3):
        total += i
    return total


print(used())
