# the examples of a docstring are one narrative: the names an example binds are the ones the
# examples after it read (check_doctest_block carries them over), while a name the module binds
# keeps the type the module gave it. It is not a test file (no `test_` function): `lython tests`
# does not collect it, so the examples never run


def double(n: int) -> int:
    """Double a number.

    >>> x = double(2)
    4

    >>> x
    4

    >>> double(x)
    8

    >>> add(x, "s")
    """
    return n * 2


def add(a: int, b: int) -> int:
    """Add two integers.

    >>> add(1, 2)
    3

    >>> add("a", "b")
    """
    return a + b