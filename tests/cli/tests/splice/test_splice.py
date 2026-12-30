# The comptime pass runs on a test file even though its constants are not folded: a splice of a
# test file is expanded into its code (compile_code, vm.cpp "SEMA -> FOLD -> LOWERING"). Turning
# the whole pass off made a splice a call at run time and the test errored.

import comptime as ct
from comptime import splice, Name, BinOp


def scaled(x: object) -> object:
    return splice(BinOp(Name("x"), "*", BinOp(2, "**", 10)))


def test_spliced() -> None:
    assert scaled(3) == 3072
