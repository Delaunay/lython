# version=2
# > 
# >> code
class CustomAnd:
    pass

a: Any = CustomAnd()
a and True
# <<


# > 
# >> code
class CustomAnd:
    def __and__(self, b: bool) -> bool:
        return True

a: Any = CustomAnd()
a and True
# <<
