# version=2
# > subscript load
# >> code
x = a[i + 1]# <<

# >> ANF
LY_0 = i + 1
x = getitem(a, LY_0)# <<

# > subscript store
# >> code
a[i] = b# <<

# >> ANF
setitem(a, i, b)# <<

# > slice
# >> code
x = a[1:n - 1:2]# <<

# >> ANF
LY_0 = n - 1
LY_1 = slice(1, LY_0, 2)
x = getitem(a, LY_1)# <<

