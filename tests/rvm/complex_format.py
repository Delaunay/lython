# complex format specs and exact comparisons with ints
for v, s in [(1 + 2j, ""), (1 + 2j, ">12"), (1 + 2j, ".2f"), (2j, ".1f"), (2j, ""), (-1.5 - 0.5j, "e"),
             (1 + 2j, ".3"), (1 + 2j, "^20.2f"), (1e20 + 1j, "g"), (1 + 2j, "+.1f"), (3 - 4j, "*<14.1e")]:
    print(repr(s), repr(format(v, s)), f"{v:{s}}")
for v, s in [(1 + 2j, "%"), (1 + 2j, "=10"), (1 + 2j, "010")]:
    try:
        format(v, s)
    except ValueError as e:
        print(repr(s), e)
print(10 ** 20 + 1 == complex(1e20, 0), 10 ** 20 == complex(1e20, 0), 2 ** 53 + 1 == complex(2 ** 53, 0), complex(1e400 if False else 5, 0) == 5, 10 ** 400 == complex(1e300, 0))
