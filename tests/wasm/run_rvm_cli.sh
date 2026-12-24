#!/bin/sh
# Runs every tests/rvm/<name>.py program with the wasm build of the register VM (node
# lython-rvm.js, the host's disk through NODERAWFS) and compares its stdout with <name>.out
#
#   run_rvm_cli.sh <node> <lython-rvm.js> <tests/rvm>
#
# The programs of tests/wasm/skip.txt are not run (the reason is there)

node="$1"
runner="$2"
dir="$3"
skip="$(dirname "$0")/skip.txt"

failed=0
passed=0
skipped=0
for program in "$dir"/*.py; do
    name=$(basename "$program" .py)
    if grep -q "^$name " "$skip"; then
        skipped=$((skipped + 1))
        continue
    fi
    actual=$(cd "$dir" && "$node" "$runner" "$name.py" 2>"${TMPDIR:-/tmp}/lython_wasm_err.$$"; echo "status=$?")
    expected=$(cat "$dir/$name.out"; echo "status=0")
    if [ "$actual" = "$expected" ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: $name"
        head -c 2000 "${TMPDIR:-/tmp}/lython_wasm_err.$$"
    fi
done
rm -f "${TMPDIR:-/tmp}/lython_wasm_err.$$"
echo "passed: $passed, failed: $failed, skipped: $skipped"
[ "$failed" -eq 0 ]
