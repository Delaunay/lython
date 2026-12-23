# repetitions too large to allocate are MemoryErrors, huge counts OverflowErrors
try:
    x = [1] * (10 ** 15)
except MemoryError:
    print("MemoryError")
try:
    x = "ab" * (10 ** 15)
except MemoryError:
    print("MemoryError")
try:
    x = [0] * (10 ** 30)
except OverflowError as e:
    print("OverflowError", e)
