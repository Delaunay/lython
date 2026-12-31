# rule: mutation_base 0
# depth: 4 budget: 120
i0: int = 0
i1: int = 1
s0: str = "a"
def f0(a: int, b: int) -> int:
    return a + b
def f1(a: int) -> int:
    return a - i0
print(f1(i1))
print(f0(i0, i1))
print(f0(i1, i0))
print(s0)
for k in range(2):
    print(k)
    pass
