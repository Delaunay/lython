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
