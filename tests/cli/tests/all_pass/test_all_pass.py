# the fixtures of `lython tests`: plain lython programs, no case header

# what the module level setup / teardown did: a test asserts on them, so the count of the
# calls is visible in the report (the output of a test that passed is dropped). A setup run
# too often or a teardown never called then fails one of them
calls: list[int] = []
torn_down: list[int] = []


def setup_module() -> None:
    calls.append(1)


def teardown_module() -> None:
    torn_down.append(1)


def test_passes() -> None:
    assert 1 + 1 == 2


def test_setup_module_once() -> None:
    # setup_module runs once for the file, not once for every test
    assert len(calls) == 1


def test_teardown_module_after_tests() -> None:
    # teardown_module runs once for the file, after its tests
    assert torn_down == []


class TestStuff:
    def setup(self) -> None:
        calls.append(1)

    def teardown(self) -> None:
        torn_down.append(1)

    def test_method(self) -> None:
        assert len([1, 2, 3]) == 3

    def test_another(self) -> None:
        assert "a" in "abc"

    def test_class_teardown_runs(self) -> None:
        # the teardown of a class runs after each of its tests
        assert len(torn_down) == 2


class NotATest:
    def test_ignored(self) -> None:
        assert False
