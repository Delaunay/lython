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


# > sema: a class body cannot leave the loop around it
# >> code
for x in [1]:
    class A:
        break
# <<

# >> error:: SyntaxError: 'break' outside loop
