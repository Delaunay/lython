from greeter import greet
from greeter import greet as hi

def main() -> str:
    message = greet("world")
    other = hi("lython")
    return message + " " + other

import greeter

print(greeter.shout("again"))