#!/usr/bin/env python3.12
"""Regenerate the expected node locations of tests/parser_test.cpp `Parser_Python_Locations`.

The test compares the locations lython gives to the expressions, statements and patterns of
a snippet with the ones python gives them (``ast.parse``).  The snippets and their expected
locations live in the ``python_locations`` array of tests/parser_test.cpp; this script reads
the snippets back from that array, recomputes the locations with python and rewrites the array.

Usage (from anywhere, python 3.12 to match the grammar lython follows)::

    python3.12 scripts/gen_python_locations.py          # rewrite tests/parser_test.cpp
    python3.12 scripts/gen_python_locations.py --check  # exit 1 if the embedded data is stale

To add a snippet, add an entry with an empty node list to the array, e.g.
``{"x = a\\n", {}},``, and run the script.
"""

import argparse
import ast
import re
import sys
from pathlib import Path

TEST_FILE = Path(__file__).resolve().parent.parent / "tests" / "parser_test.cpp"
BEGIN = "Array<PythonLocations> python_locations = {\n"
END = "};\n// clang-format on"

# python node name -> lython node name
NAMES = {
    "Tuple": "TupleExpr",
    "List": "ListExpr",
    "Dict": "DictExpr",
    "Set": "SetExpr",
    "AsyncFunctionDef": "FunctionDef",
    "AsyncFor": "For",
    "AsyncWith": "With",
    "TryStar": "Try",
}
# f-strings are not compared
SKIP = {"JoinedStr", "FormattedValue"}

ENTRY = re.compile(r'^    \{("(?:[^"\\]|\\.)*"),', re.M)


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def uncstr(s):
    return re.sub(r"\\(.)", lambda m: "\n" if m.group(1) == "n" else m.group(1), s[1:-1])


def locations(code):
    tree = ast.parse(code)
    lines = code.split("\n")
    skip = set()
    for n in ast.walk(tree):
        # the name of a type alias is an identifier in lython
        if isinstance(n, ast.TypeAlias):
            skip.add(id(n.name))
        # elif is a test of its If in lython (python: an If in orelse)
        if isinstance(n, ast.If) and lines[n.lineno - 1][n.col_offset :].startswith("elif"):
            skip.add(id(n))
    entries = []
    for n in ast.walk(tree):
        if id(n) in skip:
            continue
        if isinstance(n, (ast.expr, ast.stmt, ast.pattern)):
            name = type(n).__name__
            if name in SKIP:
                continue
            name = NAMES.get(name, name)
            entries.append(f"{name} {n.lineno}:{n.col_offset}-{n.end_lineno}:{n.end_col_offset}")
    return sorted(entries)


def generate(snippets):
    out = []
    for code in snippets:
        out.append(f"    {{{cstr(code)},\n")
        out.append("     {" + ", ".join(cstr(e) for e in locations(code)) + "}},\n")
    return "".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", action="store_true", help="only check the embedded data")
    parser.add_argument("--file", type=Path, default=TEST_FILE, help="test file to update")
    args = parser.parse_args()

    source = args.file.read_text()
    begin = source.index(BEGIN) + len(BEGIN)
    end = source.index(END, begin)
    body = source[begin:end]

    # an entry starts with `    {"code",`, followed by its node list (possibly `{}`)
    snippets = [uncstr(m) for m in ENTRY.findall(body)]

    new_body = generate(snippets)
    if args.check:
        if new_body != body:
            print(f"{args.file}: python locations are stale, run {sys.argv[0]}", file=sys.stderr)
            return 1
        return 0
    args.file.write_text(source[:begin] + new_body + source[end:])
    return 0


if __name__ == "__main__":
    sys.exit(main())
