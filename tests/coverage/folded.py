# a test that is a constant leaves no code (Compiler::compile_if, as CPython): `if False:` and
# `if 0:` are folded branches, never partial, and their bodies are not statements. The argument
# of the call is not a constant, so `answer()` really runs
import sys


def answer():
    if False:
        return "never"
    if 0:
        return "never"
    return "answer"


print(answer(), len(sys.argv))
