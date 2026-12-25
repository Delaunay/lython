#!/bin/sh
# A deeply nested program must give python's RecursionError in WebAssembly, not overflow the
# stack of the JS engine (a RangeError that kills the module): the wasm build limits the nesting
# of the AST passes (utilities/recursion.h, max_ast_depth)
#
#   deep_nesting.sh <node> <lython-rvm.js>

node="$1"
runner="$2"
dir="${TMPDIR:-/tmp}/lython_wasm_deep.$$"
mkdir -p "$dir"
trap 'rm -rf "$dir"' EXIT

fail=0
check() {
    # check <name> <expected stderr/stdout substring>
    out=$("$node" "$runner" "$dir/$1.py" 2>&1)
    case "$out" in
        *RangeError*) echo "FAILED: $1 overflowed the JS stack"; fail=1 ;;
        *"$2"*) echo "ok: $1" ;;
        *) echo "FAILED: $1"; echo "$out" | head -c 1000; fail=1 ;;
    esac
}

# the left associative chains (binary operations, and / or, comparisons) are handled by loops,
# not recursion: a long chain runs
awk 'BEGIN { printf "x = 1"; for (i = 0; i < 50000; i++) printf "+1"; print ""; print "print(x)" }' > "$dir/sum.py"
check sum "50001"

awk 'BEGIN { printf "x = 1"; for (i = 0; i < 500; i++) printf "+1"; print ""; print "print(x)" }' > "$dir/sum_ok.py"
check sum_ok "501"

awk 'BEGIN { printf "x = "; for (i = 0; i < 20000; i++) printf "-"; print "1"; print "print(x)" }' > "$dir/unary.py"
check unary "SyntaxError"

awk 'BEGIN { printf "x = "; for (i = 0; i < 5000; i++) printf "1 if 1 else "; print "1"; print "print(x)" }' > "$dir/ifexp.py"
check ifexp "SyntaxError"

awk 'BEGIN { print "f = lambda: f"; printf "x = f"; for (i = 0; i < 20000; i++) printf "()"; print ""; print "print(x)" }' > "$dir/chain.py"
check chain "RecursionError"

awk 'BEGIN { print "a = [0]"; print "a[0] = a"; printf "x = a"; for (i = 0; i < 20000; i++) printf "[0]"; print ""; print "print(x)" }' > "$dir/subscripts.py"
check subscripts "RecursionError"

# (y is bound twice: the constant folding does not reduce the chain before the lowering)
awk 'BEGIN { print "y = 2"; print "y = 2"; printf "x = y"; for (i = 0; i < 20000; i++) printf " and y"; print ""; print "print(x)" }' > "$dir/boolop.py"
check boolop "2"

awk 'BEGIN { printf "x = 1"; for (i = 0; i < 20000; i++) printf " ** 1"; print ""; print "print(x)" }' > "$dir/power.py"
check power "SyntaxError"

awk 'BEGIN { print "x = 3"; print "if x == 0: pass"; for (i = 0; i < 20000; i++) print "elif x == " i + 1 ": pass"; print "print(x)" }' > "$dir/elif.py"
check elif "RecursionError"

cat > "$dir/calls.py" <<'PY'
def f(n): return sorted([1], key=lambda x: f(n - 1)) if n else 0
try:
    f(5000)
except RecursionError as e:
    print("RecursionError", e)
PY
check calls "RecursionError maximum recursion depth exceeded"

# the recursive natives (repr, ==) of a container nested too deeply (rvm NativeRecursion)
cat > "$dir/containers.py" <<'PY'
x = []
y = []
for _ in range(100000):
    x = [x]
    y = [y]
for f in (repr, lambda a: a == y):
    try:
        f(x)
    except RecursionError as e:
        print("RecursionError", e)
PY
check containers "RecursionError maximum recursion depth exceeded in comparison"

exit $fail
