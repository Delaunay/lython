# the assert without a message: the AssertionError says what was compared. The operands are the
# values the test already evaluated, so a test with a side effect is not run twice (the iterator
# below gives 1 then 2: a second call would raise StopIteration and the test would error).

def test_values() -> None:
    assert 1 == 2


def test_side_effect_once() -> None:
    it = iter([1, 2])
    assert next(it) == 1
    assert next(it) == 5


class TestOperands:
    def test_is_not(self) -> None:
        x: object = None
        assert x is not None

    def test_lists(self) -> None:
        assert ["a"] == ["b"]

    def test_chained_comparison(self) -> None:
        # a chain keeps the operands of no comparison: the message is the assertion itself
        assert 1 < 3 < 2
