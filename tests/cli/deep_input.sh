#!/bin/sh
# Runs lython on a generated, deeply nested input: it must fail with python's error (or
# succeed), never crash.
#   deep_input.sh <lython> <kind> <n> <arguments...>
# FILE in the arguments is replaced by the generated file; the exit status is printed last
lython=$1
kind=$2
n=$3
shift 3

dir=$(mktemp -d)
file="$dir/deep.ly"

awk -v n="$n" -v kind="$kind" 'BEGIN {
    q = sprintf("%c", 39)
    if (kind == "if") {
        for (i = 0; i < n; i++) { for (j = 0; j < i; j++) printf " "; printf "if 1:\n" }
        for (j = 0; j < n; j++) printf " "
        printf "x = 1\n"
    } else {
        printf "x = "
        if (kind == "sum")    { printf "1"; for (i = 1; i < n; i++) printf "+1" }
        if (kind == "and")    { printf "1"; for (i = 1; i < n; i++) printf " and 1" }
        if (kind == "cmp")    { printf "0"; for (i = 1; i < n; i++) printf " < %d", i }
        if (kind == "attr")   { printf "(1)"; for (i = 0; i < n; i++) printf ".real" }
        if (kind == "sub")    { printf "1"; for (i = 0; i < n; i++) printf "[0]" }
        if (kind == "neg")    { for (i = 0; i < n; i++) printf "-"; printf "1" }
        if (kind == "not")    { for (i = 0; i < n; i++) printf "not "; printf "1" }
        if (kind == "parens") { for (i = 0; i < n; i++) printf "("; printf "1"; for (i = 0; i < n; i++) printf ")" }
        if (kind == "lists")  { for (i = 0; i < n; i++) printf "["; printf "1"; for (i = 0; i < n; i++) printf "]" }
        if (kind == "fstr")   { for (i = 0; i < n; i++) printf "f%s{", q; printf "1"; for (i = 0; i < n; i++) printf "}%s", q }
        printf "\n"
    }
    print "print(x)"
}' > "$file"

count=$#
while [ "$count" -gt 0 ]; do
    arg=$1
    shift
    if [ "$arg" = FILE ]; then
        arg=$file
    fi
    set -- "$@" "$arg"
    count=$((count - 1))
done

"$lython" "$@" 2>&1
status=$?
rm -rf "$dir"
echo "status=$status"
