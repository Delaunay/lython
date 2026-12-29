# the body of the loop never runs: its branch is partial
total = 0
for i in range(0):
    total += i
print(total)
