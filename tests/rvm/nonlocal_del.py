# a nested function can unbind a variable of the enclosing function
def outer():
    x = 1

    def drop():
        nonlocal x
        del x

    drop()
    try:
        print(x)
    except NameError as e:
        print(type(e).__name__, e)


outer()
