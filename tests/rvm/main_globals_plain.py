# without annotations, the __main__ module has an empty __annotations__ too
print(list(globals()))
print(__annotations__, __doc__)
