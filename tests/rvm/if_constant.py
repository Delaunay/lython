# an `if` / `elif` whose test is a constant compiles no test (Compiler::compile_if): a false one
# drops its body, a true one ends the chain
import sys


def chain(n):
    if False:
        return "dead"
    elif n > 1:
        return "many"
    elif 1:
        out = "true constant"
    elif n > 0:
        return "dead too"
    else:
        return "dead else"
    return out


def all_false(n):
    if 0:
        return "dead"
    elif None:
        return "dead"
    else:
        n += 1
    return n


def no_clause(n):
    if False:
        n = 0
    return n


print(chain(len(sys.argv)), chain(len(sys.argv) + 1))
print(all_false(1), no_clause(2))
