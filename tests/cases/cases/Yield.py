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

# > sema: a `return` before the first `yield` is a return of a generator too
# >> code
def gen(flag: bool) -> i32:
    if flag:
        return "s"
    yield 1

def main():
    yield from gen(False)
# <<

# > sema: a lambda whose body yields is a generator
# >> code
f = lambda: (yield 1)
print(list(f()))
g = lambda x: (yield x * 2)
print(list(g(3)))
# <<

# > sema: a call of a generator function gives generator[T], the elements are what it yields
# >> code
def gen() -> i32:
    yield 1
g: str = gen()
print(list(gen()))
# <<

# >> error:: TypeError: expression `g` of type `str` is not compatible with expression `gen()` of type `generator[i32]`

# > sema: a directly called lambda keeps the checks of a call of a function value
# >> code
y = (lambda x: x + 1)(1, 2)
# <<

# >> error:: TypeError: lambda x: x + 1() takes 1 positional argument but 2 were given

# > sema: a directly called lambda gives the type of its body
# >> code
z: str = (lambda: 1)()
# <<

# >> error:: TypeError: expression `z` of type `str` is not compatible with expression `(lambda: 1)()` of type `i32`

# > sema: a generator lambda keeps the checks of a call of a function value
# >> code
a = (lambda: (yield 1))(5)
# <<

# >> error:: TypeError: lambda: (yield 1)() takes 0 positional arguments but 1 was given

# > sema: a generator lambda called through a name is a generator function too
# >> code
gl = lambda: (yield 7)
print(list(gl()))
# <<

# > sema: the same inside a function (SEMA_Soundness generator_lambda_name)
# >> code
gl = lambda: (yield 7)
def use() -> i32:
    return 0
print(use())
# <<
