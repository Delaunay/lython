# the fixtures of `lython tests`: plain lython programs, no case header

def setup_module() -> None:
    print("SETUP_MODULE")


def teardown_module() -> None:
    print("TEARDOWN_MODULE")


class TestStuff:
    def setup(self) -> None:
        print("SETUP")

    def teardown(self) -> None:
        print("TEARDOWN")

    def test_method(self) -> None:
        assert len([1, 2, 3]) == 3

    def test_another(self) -> None:
        assert "a" in "abc"


class NotATest:
    def test_ignored(self) -> None:
        assert False