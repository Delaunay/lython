# the report of `lython tests --json <file>`: read it with the json module and check the records
# of the run of tests/cli/tests/failure (see the ctest lython_tests_json).
#
#   lython tests tests/cli/tests/failure --json <file>
#   lython rvm --file tests/cli/tests/check.py <file>

import json
import sys


def records(report: dict) -> list[dict]:
    return report["tests"]


def test_report_is_a_document(report: dict) -> None:
    # every member of the report is always written
    for key in ["exit_code", "collected", "passed", "failed", "errors", "tests"]:
        assert key in report


def test_counts(report: dict) -> None:
    assert report["collected"] == 2
    assert report["passed"] == 1
    assert report["failed"] == 1
    assert report["errors"] == 0
    assert report["exit_code"] == 1


def test_tests(report: dict) -> None:
    tests = records(report)
    assert len(tests) == 2
    for test in tests:
        # every member of a test is always written (null when it is not known)
        for key in ["id", "file", "class", "name", "kind", "outcome", "duration", "message",
                    "traceback", "diagnostics"]:
            assert key in test
        assert test["kind"] == "test"
        assert test["class"] is None
        assert test["diagnostics"] == []


def test_passing_test(report: dict) -> None:
    test = records(report)[0]
    # the id starts with the path the runner was given
    assert test["id"].endswith("failure/test_failure.py::test_ok")
    assert test["name"] == "test_ok"
    assert test["outcome"] == "passed"
    assert test["message"] is None
    assert test["traceback"] is None


def test_failing_test(report: dict) -> None:
    test = records(report)[1]
    assert test["name"] == "test_fails"
    assert test["outcome"] == "failed"
    # the operands of the comparison: the assertion says what was compared
    assert test["message"] == "AssertionError: assert 1 == 2"
    assert "test_failure.py" in test["traceback"]
    assert "assert 1 == 2" in test["traceback"]


def main() -> None:
    text: str = open(sys.argv[1]).read()
    report: dict = json.loads(text)
    test_report_is_a_document(report)
    test_counts(report)
    test_tests(report)
    test_passing_test(report)
    test_failing_test(report)
    print("the report is what the runner says it is")


main()