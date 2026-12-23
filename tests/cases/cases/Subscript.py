# version=2
# > 
# >> code
a[b]# <<

# >> error:: NameError: name 'a' is not defined
# >> error:: NameError: name 'b' is not defined

# > 
# >> code
def fun(a: list[i32]) -> i32:
    return a[0]
# <<

# >> call
fun([1, 2])# <<

# > sema: array index
# >> code
x = [1, 2]
y = x[0]
# <<

# >> type:: i32

# > sema: tuple constant index
# >> code
x = 1, "a"
y = x[1]
# <<

# >> type:: str

# > sema: tuple negative constant index
# >> code
x = 1, "a"
y = x[- 2]
# <<

# >> type:: i32

# > sema: tuple index out of range
# >> code
x = 1, "a"
y = x[- 3]
# <<

# >> error:: IndexError: tuple index out of range


# > 
# >> code
class Grid:
    def __setitem__(self, key: i32, value: f64):
        pass

class ReadOnly:
    def __getitem__(self, key: i32) -> i32:
        return key

def fun(a: list[i32], d: dict[str, f64], t: tuple[i32, i32], s: str, g: Grid, r: ReadOnly):
    a[0] = 1
    a[1] = "x"
    a[0:1] = [2]
    d["k"] = 1.5
    d["k"] = "v"
    t[0] = 1
    s[0] = "a"
    g[1] = 2.5
    g[1] = "no"
    r[0] = 1
    a[0] += 1
# <<

# >> error:: TypeError: expression `a[1]` of type `i32` is not compatible with expression `"x"` of type `str`
# >> error:: TypeError: expression `d["k"]` of type `f64` is not compatible with expression `"v"` of type `str`
# >> error:: TypeError: 'tuple' object does not support item assignment
# >> error:: TypeError: 'str' object does not support item assignment
# >> error:: TypeError: expression `g[1]` of type `f64` is not compatible with expression `"no"` of type `str`
# >> error:: TypeError: 'ReadOnly' object does not support item assignment
