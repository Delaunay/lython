#!/bin/bash
# Smoke test of a lython binary: `lython --version`, then a few tests/rvm programs run with
# `lython rvm --file` and their stdout compared with the expected <name>.out
#
#   scripts/ci/smoke_test.sh <lython> [name...]     (names of tests/rvm/<name>.py; --all: every one)
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lython="$(realpath "$1")"
shift

programs=("$@")
if [ "${#programs[@]}" -eq 0 ]; then
    programs=(basics classes containers generators exceptions asyncio_module imports)
elif [ "${programs[0]}" = "--all" ]; then
    programs=()
    for program in "$root"/tests/rvm/*.py; do
        programs+=("$(basename "$program" .py)")
    done
fi

"$lython" --version || { echo "FAILED: lython --version"; exit 1; }

dir="$root/tests/rvm"
err="$(mktemp)"
trap 'rm -f "$err"' EXIT

failed=0
passed=0
for name in "${programs[@]}"; do
    if [ ! -f "$dir/$name.py" ] || [ ! -f "$dir/$name.out" ]; then
        echo "FAILED: $name (no tests/rvm/$name.py or .out)"
        failed=$((failed + 1))
        continue
    fi
    # the programs import their sibling modules: run from tests/rvm
    actual=$(cd "$dir" && timeout 60 "$lython" rvm --file "$name.py" 2>"$err"; echo "status=$?")
    expected=$(cat "$dir/$name.out"; echo "status=0")
    if [ "$actual" = "$expected" ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: $name"
        diff <(echo "$expected") <(echo "$actual") | head -20
        head -c 2000 "$err"
    fi
done

echo "smoke test: passed: $passed, failed: $failed"
[ "$failed" -eq 0 ]
