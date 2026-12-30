def test_ok() -> None:
    assert True


def test_fails() -> None:
    # an assert without a message: the assertion is what it says, not a message of its own
    assert 1 == 2