# a module whose examples are checked by sema against the bindings of the module: the diagnostics
# they report are at the line of their `>>>`, not at the line of the snippet they were analysed
# from (tests/doctest_test.cpp, doctest_checked_example). It is not a test file (no `test_`
# function): `lython tests` does not collect it, so the examples never run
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
