# integer and float arithmetic in a while loop
def run(n):
    i = 0
    acc = 0
    f = 0.0
    while i < n:
        acc = (acc + i * 3) % 1000003
        f = f * 0.5 + i
        i += 1
    return acc, f


print(run(3000000))
