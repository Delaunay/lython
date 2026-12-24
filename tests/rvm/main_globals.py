"""The globals of the __main__ module."""

count: int = 0

print(list(globals()))
print(__name__, __doc__, __package__, __spec__, __cached__)
print(type(__file__), __file__.endswith("main_globals.py"), "__loader__" in globals())
print(__annotations__)
import builtins
import sys

print(__builtins__ is builtins, sys.modules["__main__"].__file__ == __file__)
print(sys.modules["__main__"].count, sys.modules["__main__"].__annotations__ is __annotations__)
