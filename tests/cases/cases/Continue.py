# version=2
# > 
# >> code
continue# <<

# >> error:: SyntaxError: 'continue' not properly in loop

# > sema: continue inside loop
# >> code
for i in [1, 2]:
    continue
# <<

# >> type:: i32
