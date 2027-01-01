# version=2
# > 
# >> code
yield a# <<

# >> error:: SyntaxError: 'yield' outside function
# >> error:: NameError: name 'a' is not defined

# > 
# >> code
yield 1, 2# <<

# >> error:: SyntaxError: 'yield' outside function

# > 
# >> code
yield# <<

# >> error:: SyntaxError: 'yield' outside function

# > case: VM_Generator
# >> code
def range(n: i32) -> i32:
    c: i32 = 0
    while c < n:
        yield c
        c += 1

def fun() -> i32:
    acc: i32 = 0
    for i in range(10):
        acc += i
    return acc
# <<


# >> call
fun()# <<


# >> result
45# <<

# > sema: iterate a generator
# >> code
def gen() -> i32:
    yield 1

for v in gen():
    pass
# <<

# >> type:: i32


# > 
# >> code
def gen() -> i32:
    yield 1
    yield "s"
    x = yield 2
# <<

# >> error:: TypeError: expression `"s"` of type `str` is not compatible with type `i32`


# > sema: yield in a class body
# >> code
def fun():
    class A:
        yield 1
# <<

# >> error:: SyntaxError: 'yield' outside function

# > sema: the value of a return in a generator is not the yielded type
# >> code
def gen() -> i32:
    yield 1
    return "s"

def main():
    r = yield from gen()
    yield r

print(list(main()))
# <<

# > sema: a lambda whose body yields is a generator
# >> code
f = lambda: (yield 1)
print(list(f()))
g = lambda x: (yield x * 2)
print(list(g(3)))
# <<
