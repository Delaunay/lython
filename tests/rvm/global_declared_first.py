# a module variable no statement at module level binds: the functions that declare it `global`
# share its binding, the first one to assign it gives it its type
def bump():
    global total
    total = 0


def add():
    global total
    total = total + 21


def show():
    return total


bump()
add()
print(show(), total)

# a `global` declaration of a name the module binds at module level keeps that binding
counter = 1


def use_counter():
    global counter
    return counter


def set_counter():
    global counter
    counter = 2


print(use_counter(), set_counter(), counter)

# a `global` name inside a nested function and inside a class body
def outer():
    def inner():
        global nested
        nested = 3

    inner()
    return nested


class Holder:
    def set(self):
        global held
        held = 4


print(outer(), Holder().set(), held)

# the variable of a comprehension is its own name, not the module variable of the same name
def shadow():
    global picked
    picked = 7
    return [picked for picked in ["a", "b"]]


print(shadow(), picked)
