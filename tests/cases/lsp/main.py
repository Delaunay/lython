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
