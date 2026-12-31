import nav_greeter
from nav_greeter import greet
from nav_greeter import shout as yell
message = greet("world")
greeting = message
print(nav_greeter.shout("again"))
print(yell("x"))
print(undefined_name)


def helper(count: int) -> int:
    total = count + 1
    return total


def main():
    print(helper(2))
    print(greeting)


main()


def other():
    message = 2
    print(message)


def greet2(greet):
    return greet


def g1():
    global message
    message = 3
    print(message)


class C2:
    greeting = 1

    def m(self):
        return greeting


def g2():
    print([message for message in range(3)])
    return message


def g3():
    from nav_greeter import shout as greeting
    return greeting


def g4(s):
    s += greeting


def g5():
    try:
        pass
    except ValueError as message:
        return message


def g6(s):
    match s:
        case [message]:
            return message


def g7():
    import message.path
    return message


def g8():
    del greeting


def g9():
    return [message for message in range(message)]
