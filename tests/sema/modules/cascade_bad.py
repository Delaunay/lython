# A module with a sema error of its own, imported by tests/sema_test.cpp
# (SEMA_Soundness, imported_module_errors_are_checked). The names of a module sema read are
# bound even when its analysis reported errors: the importer is checked with them.
def f(a: int) -> int:
    return a


class K:
    pass


oops: int = "a"