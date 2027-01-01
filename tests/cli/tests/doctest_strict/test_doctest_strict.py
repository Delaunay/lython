# the fixtures of `lython tests --strict`: an example the sema of the module rejects
# (`add` takes two integers, the example gives it two strings) is a diagnostic of the run, at the
# line of its `>>>` and not at the line of the snippet it was analysed from


def add(a: int, b: int) -> int:
    """Adds two numbers.

    >>> add("a", "b")
    'ab'
    """
    # a marker line, so the line of the example above is not the last one of the file
    return a + b


def test_add() -> None:
    assert add(1, 2) == 3