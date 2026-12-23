# version=2
# > lambda to function
# >> code
f = lambda a, b=1: a + b# <<

# >> ANF
def LY_0(a, b=1):
    return a + b


f = LY_0# <<

