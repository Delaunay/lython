# __debug__ is a constant of the interpreter (True without -O)
import builtins


def f():
    if __debug__:
        return "debug"
    return "optimized"


print(f(), __debug__, builtins.__debug__, type(__debug__))
for code in ("__debug__ = 1", "def f(__debug__): pass", "del __debug__", "f(__debug__=1)"):
    try:
        compile(code, "<test>", "exec")
    except SyntaxError as e:
        print("SyntaxError", e.msg)
