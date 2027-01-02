# a module whose examples are checked by sema against the bindings of the module (the fixtures of
# tests/doctest_test.cpp, doctest_checked_example*): the diagnostics they report are at the line
# of the example that made them, not at the line of the snippet they were analysed from. It is not
# a test file (no `test_` function): `lython tests` does not collect it, so the examples never run


def add(a: int, b: int) -> int:
    """Add two integers.

    >>> add(1, 2)
    3

    >>> add("a", "b")
    """
    return a + b


def greet(name: str) -> str:
    """Greet somebody.

    >>> greet("lython")
    'hello lython'

    >>> greet(unknown_name)
    """
    return "hello " + name


def total(a: int, b: int) -> int:
    """Add two integers, over several lines of the example.

    >>> for i in range(2):
    ...     total(i, "z")
    """
    return a + b


class Point:
    """A point of the plane.

        >>> Point(1, 2) > Point(0, 0)
        True

        >>> Point(3, 4).x
        3

        >>> Point(1, 2).x
        1
    """

    def __init__(self, x: int, y: int) -> None:
        self.x = x
        self.y = y


def area(radius: float) -> float:
    """The area of a circle.

    >>> area(1.0) > 3.0
    False
    """
    return 3.14 * radius * radius


def show(name: str) -> None:
    """Say hello, and keep the name for the next example of the docstring.

    >>> name = "lython"
    >>> show(name)
    >>> show(name)
    """


def twice(name: str) -> None:
    """Say hello twice, with a name the example binds itself.

    >>> who = "lython"
    >>> show(who)
    >>> show(who)
    """