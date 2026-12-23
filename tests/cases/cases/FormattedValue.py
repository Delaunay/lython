# version=2
# > 
# >> code
class P:
    pass
class F:
    def __format__(self, spec: str) -> str:
        return spec
def use(i: i32, f: f64, s: str, b: bool, p: P, q: F, w: i32) -> str:
    ok = f"{i:>10,d}|{i:x}|{i:.2f}|{f:.3e}|{f:%}|{s:<5}|{s:^10s}|{b:d}|{i!r:>5}|{q:anything}|{i:{w}}|{f:z.1f}|{i:_}"
    bad1 = f"{i:s}"
    bad2 = f"{f:d}"
    bad3 = f"{s:d}"
    bad4 = f"{i:.2}"
    bad5 = f"{s:+}"
    bad6 = f"{s:#}"
    bad7 = f"{s:=5}"
    bad8 = f"{s:,}"
    bad9 = f"{p:>5}"
    bad10 = f"{i:abc}"
    return ok
# <<

# >> error:: ValueError: Unknown format code 's' for object of type 'int'
# >> error:: ValueError: Unknown format code 'd' for object of type 'float'
# >> error:: ValueError: Unknown format code 'd' for object of type 'str'
# >> error:: ValueError: Precision not allowed in integer format specifier
# >> error:: ValueError: Sign not allowed in string format specifier
# >> error:: ValueError: Alternate form (#) not allowed in string format specifier
# >> error:: ValueError: '=' alignment not allowed in string format specifier
# >> error:: ValueError: Cannot specify ',' with 's'.
# >> error:: TypeError: unsupported format string passed to P.__format__
# >> error:: ValueError: Invalid format specifier 'abc' for object of type 'int'
