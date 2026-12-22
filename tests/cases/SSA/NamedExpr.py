# version=2
# > walrus
# >> code
x = (y := f(a)) + y# <<

# >> SSA
y = f(a)
x = y + y# <<

