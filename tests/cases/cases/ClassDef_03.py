# version=2
# > 
# >> code
class Name:
    pass

a = Name()
a.x
a.y = 2
# <<

# >> error:: AttributeError: 'Name' has no attribute 'x'
# > 
# >> code
class Custom:
    def __init__(self, a: i32):
        self.a = a

a = Custom(1)
# <<

# > 
# >> code
class Name:
    def __init__(self, x: i32):
        self.x = x

a = Name(2)
a.x
a.x = 4
# <<
