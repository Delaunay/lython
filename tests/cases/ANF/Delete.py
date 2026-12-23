# version=2
# > delete targets
# >> code
del a, o.x, l[0]# <<

# >> ANF
del a
delattr(o, "x")
delitem(l, 0)# <<

