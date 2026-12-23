# version=2
# > simple test is kept
# >> code
while i:
    i -= 1
# <<

# >> SSA
while i:
    i -= 1# <<

# > test needing statements
# >> code
while f(i) < 10:
    i += 1
else:
    done()
# <<

# >> SSA
LY_2 = False
while True:
    LY_0 = f(i)
    LY_1 = LY_0 < 10
    if not LY_1:
        LY_2 = True
        break
    i += 1
if LY_2:
    done()# <<

