# the site builtins exit() and quit(): _sitebuiltins.Quitter instances raising SystemExit
import builtins

print(repr(exit))
print(str(quit))
print(type(exit).__name__, type(exit).__module__, exit.name, quit.name, exit.eof)
print(builtins.exit is exit, callable(exit), callable(quit))

for args, kwargs in [((), {}), ((3,), {}), ((None,), {}), (("bye",), {}), ((), {"code": 4})]:
    try:
        exit(*args, **kwargs)
    except SystemExit as e:
        print("exit", repr(e.code), e.args)
    try:
        quit(*args, **kwargs)
    except SystemExit as e:
        print("quit", repr(e.code), e.args)

try:
    exit(1, 2)
except TypeError as e:
    print(e)


def leave():
    try:
        quit(7)
    finally:
        print("finally")


try:
    leave()
except BaseException as e:
    print(type(e).__name__, e.code)
