# version=2
# > except as unbinds the name at the end of the handler
# >> code
try:
    f()
except E as e:
    g(e)
except F:
    pass# <<

# >> ANF
try:
    f()
except E as e:
    try:
        g(e)
    finally:
        e = None
        del e
except F:
    pass# <<


# > except* as unbinds the name at the end of the handler too
# >> code
try:
    f()
except* E as e:
    g(e)
except* (F, G):
    pass
else:
    h()# <<

# >> ANF
try:
    f()
except* E as e:
    try:
        g(e)
    finally:
        e = None
        del e
except* (F, G):
    pass
else:
    h()# <<
