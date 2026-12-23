# version=2
# > 
# >> code
a.b# <<

# >> error:: NameError: name 'a' is not defined


# > 
# >> code
class Point:
    x: i32
    y: i32

def fun(a: Point) -> i32:
    return a.x
# <<

# >> call
fun(Point(0, 1))# <<

# >> result:: 0


# > case
# >> code
a.x

# >> SSA
getattr(a, "x")# <<

# >> error:: NameError: name 'a' is not defined

# > case
# >> code
a.x = b
# <<

# >> SSA
setattr(a, "x", b)# <<

# >> error:: NameError: name 'b' is not defined
# >> error:: NameError: name 'a' is not defined



# > 
# >> code
def use(xs: list[i32], d: dict[str, f64], st: set[str], s: str, t: tuple[i32, i32]) -> i32:
    xs.append(1)
    xs.append("a")
    xs.insert(0, 2)
    p: i32 = xs.pop()
    v: f64 = d.get("k", 1.0)
    ks: list[str] = d.keys()
    for k, val in d.items():
        kk: str = k
        vv: f64 = val
    st.add("x")
    st.add(1)
    words: list[str] = s.split(",")
    joined: str = ",".join(words)
    up: str = s.upper().strip()
    b: bool = s.startswith("a") and s.isdigit()
    n: i32 = s.find("x") + t.count(1)
    xs.missing()
    d.nope
    bad: i32 = s.lower()
    return p
# <<

# >> error:: TypeError: expression `"a"` of type `str` is not compatible with type `i32`
# >> error:: TypeError: expression `1` of type `i32` is not compatible with type `str`
# >> error:: AttributeError: 'list' object has no attribute 'missing'
# >> error:: AttributeError: 'dict' object has no attribute 'nope'
# >> error:: TypeError: expression `bad` of type `i32` is not compatible with expression `s.lower()` of type `str`
