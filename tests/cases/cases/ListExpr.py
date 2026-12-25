# version=2
# > 
# >> code
[a, b, c]# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'c' is not defined

# > 
# >> code
def fun(a: i32) -> list[i32]:
    return [a, a, a]
# <<

# >> call
fun(1)# <<



# > 
# >> code
mixed = [1, "a", [2]]
numbers = [1, 2.5]
x: f64 = numbers[0]
table = {"a": 1, "b": "two"}
# <<
