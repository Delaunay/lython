# version=2
# > delete targets
# >> code
del a, o.x, l[0]# <<

# >> ANF
del a
__builtin_delattr(o, "x")
__builtin_delitem(l, 0)# <<

