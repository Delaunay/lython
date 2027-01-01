# the fixtures of `lython tests`: a test function and a docstring example, both pass

"""The module of the doctest fixtures.

>>> add(2, 3)
5
"""


def add(a: int, b: int) -> int:
    """Adds two numbers.

    >>> add(2, 3)
    5
    """
    return a + b


def test_add() -> None:
    assert add(2, 3) == 5