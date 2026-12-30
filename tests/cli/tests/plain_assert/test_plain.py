# The assertions that keep no operands (an assertion of no comparison shape, a chained
# comparison): the AssertionError has no message of its own, and the runner reports the line of
# the source that was asserted (`assert <the source line>`, without its indentation).

def truthy(x: object) -> bool:
    return bool(x)


def test_plain_assert() -> None:
    assert truthy(0)


def test_chained_comparison() -> None:
    # a chain keeps the operands of no single comparison: the source line is the message
    assert 1 < 3 < 2


def test_message_kept() -> None:
    assert truthy(0), "very bad"
