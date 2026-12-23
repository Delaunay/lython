# version=2
# > walrus
# >> code
x = (y := f(a)) + y# <<

# >> ANF
y = f(a)
x = y + y# <<

