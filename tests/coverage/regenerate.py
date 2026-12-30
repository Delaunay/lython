#!/usr/bin/env python3
"""Regenerate the expected reports of tests/coverage/ from the programs themselves.

The report of a run is what the coverage records (src/rvm/coverage.h), so the expected files are
written from the binary: `lython rvm --coverage --file <program> --coverage-report <format>`.
The path the report holds is the one the test runs the program under (tests/coverage/<name>.py),
so the report is written from the source tree with that relative path.
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LYTHON = ROOT / "build/build/Debug/bin/lython"
FOLDER = ROOT / "tests/coverage"

# the programs and the arguments the test runs them with (tests/rvm_coverage_test.cpp): the
# programs read `len(sys.argv)`, the extra arguments are what makes their calls non-constant
PROGRAMS = {
    "if_else": 2,
    "loop_never": 1,
    "short_circuit": 1,
    "never_called": 2,
    "folded": 2,
    "pragma": 2,
}

FORMATS = ["txt", "lcov", "json", "annotate"]


def report(name: str, fmt: str) -> str:
    """the report of one program in one format, the path of the run relative to the source tree"""
    # `--coverage=<format>` is the spelling of the ticket: argparse has no option with an `=`
    # value, the command reads it off the command line of the process (src/cli/coverage_options.cpp)
    # `txt` is the file of the text report, the format of the binary is `text`
    report_format = "text" if fmt == "txt" else fmt
    arguments = [str(LYTHON), "rvm", f"--coverage={report_format}",
                 "--file", f"tests/coverage/{name}.py"]
    for i in range(1, PROGRAMS[name]):
        arguments.append(str(i))
    done = subprocess.run(arguments, cwd=ROOT, capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit(f"{name}: {done.returncode}\n{done.stdout}\n{done.stderr}")
    # the report is what the binary prints after the output of the program: the text report starts
    # at the header line, the others at their first record
    lines = done.stdout.splitlines()
    start = 0
    for i, line in enumerate(lines):
        if report_format == "text" and line.startswith("Name "):
            start = i
            break
        if report_format == "lcov" and line.startswith("SF:"):
            start = i
            break
        if report_format == "json" and line.lstrip().startswith("{"):
            start = i
            break
        if report_format == "annotate" and (line.startswith("# ")
                                            or line[:7] in (">>>>>> ", "!!!!! ", "????? ")):
            start = i
            break
    return "\n".join(line.rstrip() for line in lines[start:]) + "\n"


def main() -> None:
    for name in sorted(PROGRAMS):
        for fmt in FORMATS:
            path = FOLDER / f"{name}.{fmt}"
            text = report(name, fmt)
            old = path.read_text() if path.exists() else ""
            if old != text:
                path.write_text(text)
                print(f"wrote {path.relative_to(ROOT)}")
            else:
                print(f"same  {path.relative_to(ROOT)}")


if __name__ == "__main__":
    main()