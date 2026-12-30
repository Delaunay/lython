# the body of the loop never runs: the test ran, the body never did
total = 0
for i in range(0):
    total += i
print(total)
