# the AST of a file as a JSON document (`lython lint --ast-json`): one object per node, with the
# stable id of the node, its kind, its range, the type sema gave it and its fields
def f(x: int) -> int:
    return x + 1


f(1)