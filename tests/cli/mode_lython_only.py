# a file that fails in lython mode and passes in python mode: the "one name, one type"
# rule of lython (E-lython-redeclared) is not a diagnostic python has (docs/mode.rst)
x: int = 1
x: str = "s"
