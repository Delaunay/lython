import sys

print("argv", sys.argv[1:])
print("to stderr", file=sys.stderr)
sys.stderr.write("written to stderr\n")
try:
    sys.exit(int(sys.argv[1]))
finally:
    print("finally")
print("not reached")
