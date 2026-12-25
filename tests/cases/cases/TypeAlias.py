# version=2
# > 
# >> code
type Number = int# <<


# > sema: the value is evaluated lazily, it can reference later names
# >> code
type Later = list[Point]

class Point:
    x: i32
# <<


# > 
# >> code
type Pair[T, *Ts, **P] = tuple[T, T]
type Bounded[T: int, U: (str, bytes)] = dict[T, U]
# <<


# > sema: type is a soft keyword
# >> code
def fun(type: i32) -> i32:
    return type
# <<

# >> call
fun(1)# <<


# > sema: the annotation scopes of a class body see the class variables
# >> code
class Holder:
    Y = int
    type X[T] = dict[T, Y]
    def get[T](self, x: T, y: Y) -> T:
        return x
    class Inner[T](list[Y]):
        pass
# <<


# > sema: they cannot contain a lambda (python 3.12)
# >> code
class Holder:
    type X = lambda: 1
# <<

# >> error:: SyntaxError: Cannot use lambda in annotation scope within class scope


# > sema: nor a comprehension
# >> code
class Holder:
    type X[T] = [y for y in ()]
# <<

# >> error:: SyntaxError: Cannot use comprehension in annotation scope within class scope


# > sema: the type parameters of a generic class are not names after it
# >> code
class Box[T]:
    pass

Leak = T
# <<

# >> error:: NameError: name 'T' is not defined
