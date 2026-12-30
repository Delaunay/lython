# the sandbox of `lython rvm --sandbox` / `--allow=<list>` / `--deny=<list>` (src/rvm/limits.h)
#
#   --sandbox        no capability, the modules that touch the OS refused (_os, threads), print()
#                    goes to the buffer of the VM: nothing on stdout, open() is refused
#   --allow=X        exactly the capabilities X names (the rest is refused)
#   --deny=X         the capabilities X names taken out of the whole set (the rest is granted)
import math

print("hello")
print(math.factorial(5))
try:
    print("read:", open(__file__).read(5))  # a file that exists on every OS: this one
except ModuleNotFoundError as e:
    print("refused:", e)