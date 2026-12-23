# version=2
# > if elif else
# >> code
if a < b:
    x = 1
elif c:
    x = 2
elif f(d):
    x = 3
else:
    x = 4
# <<

# >> ANF
LY_0 = a < b
if LY_0:
    x = 1
elif c:
    x = 2
else:
    LY_1 = f(d)
    if LY_1:
        x = 3
    else:
        x = 4# <<

