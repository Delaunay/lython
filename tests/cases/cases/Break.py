# version=2
# > 
# >> code
break# <<

# >> error:: SyntaxError: 'break' outside loop

# > sema: break inside loop
# >> code
while True:
    break
# <<


# > sema: break inside nested function
# >> code
def fun():
    for i in [1]:
        def g():
            break
# <<

# >> error:: SyntaxError: 'break' outside loop
