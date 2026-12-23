# version=2
# > 
# >> code
pass# <<


# > case: VM_pass
# >> code
def fun(a: i32) -> i32:
    while False:
        pass
    return 0
# <<


# >> call
fun(0)# <<

# >> result
0# <<


# > 
# >> code
def fun():
    pass
# <<

# >> call
fun()# <<
