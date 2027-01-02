# the fixture of `lython tests --strict` over the examples of a docstring: the module function
# `add` takes two `int`, its example calls it with two `str`. The example is reported at the line
# of its `>>>` (line 9), with the `^` under the call and not under the `>>> ` prompt
def add(a: int, b: int) -> int:
    """Adds two numbers.

    >>> add("a", "b")
    """
    return a + b
