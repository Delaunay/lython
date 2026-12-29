#!/usr/bin/env python3
"""Run the benchmarks of tests/bench with lython and CPython and print the wall times.

Not part of ctest (timings are noisy): run it by hand on an optimized build, e.g.

    cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo -DNO_LLVM=1 ... && ninja lython
    python3 scripts/bench.py --lython build/bin/lython

Each program runs --repeat times, the median wall time is reported. The output of lython must be
the output of CPython (a mismatch is reported). --save writes the lython times to a json file,
--compare <file> adds a column with the times of an earlier --save (before / after a change).

--coverage times every program twice, once without and once with `lython rvm --coverage` (the line
and branch coverage of the VM, docs/coverage.rst) and prints the ratio of the two medians: the
overhead of the coverage, both with the feature off (one predicted branch per instruction) and
with the reports on. The ratio is written to the --save file too, under "<name>.cov".
"""

import argparse
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BENCH_DIR = os.path.join(os.path.dirname(HERE), "tests", "bench")

# `lython rvm --coverage` (docs/coverage.rst). Set to False to time the flag against a build that
# does not have it yet: every program is then timed twice without coverage and the ratio is 1.00x.
COVERAGE_FLAG = True


def run(cmd):
    start = time.perf_counter()
    proc = subprocess.run(cmd, capture_output=True, text=True)
    elapsed = time.perf_counter() - start
    return elapsed, proc.returncode, proc.stdout, proc.stderr


def median_time(cmd, repeat):
    times = []
    out = None
    for _ in range(repeat):
        elapsed, code, stdout, stderr = run(cmd)
        if code != 0:
            return None, stdout + stderr
        times.append(elapsed)
        out = stdout
    return statistics.median(times), out


def coverage_run(cmd, repeat):
    """the median time of `cmd` with `--coverage`, and the report it prints (stderr)"""
    times = []
    report = ""
    for _ in range(repeat):
        elapsed, code, stdout, stderr = run(cmd)
        if code != 0:
            return None, stdout + stderr
        times.append(elapsed)
        report = stderr
    return statistics.median(times), report


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--lython", default="lython", help="the lython executable")
    parser.add_argument("--python", default="/usr/bin/python3.12", help="the CPython executable")
    parser.add_argument("--repeat", type=int, default=5, help="runs per program (the median is reported)")
    parser.add_argument("--save", help="write the lython times to this json file")
    parser.add_argument("--compare", help="a json file of an earlier --save: show its times too")
    parser.add_argument("--no-python", action="store_true", help="do not run CPython")
    parser.add_argument(
        "--coverage",
        action="store_true",
        help="time every program with and without `lython rvm --coverage` and print the ratio "
        "(the overhead of the coverage of the VM)",
    )
    parser.add_argument("names", nargs="*", help="run only these benchmarks (file names without .py)")
    args = parser.parse_args()

    programs = sorted(f[:-3] for f in os.listdir(BENCH_DIR) if f.endswith(".py"))
    if args.names:
        programs = [p for p in programs if p in args.names]

    before = {}
    if args.compare:
        with open(args.compare) as f:
            before = json.load(f)

    header = f"{'benchmark':<20}{'lython':>10}"
    if before:
        header += f"{'before':>10}{'speedup':>9}"
    if not args.no_python:
        header += f"{'cpython':>10}{'ratio':>8}"
    if args.coverage:
        header += f"{'coverage':>10}{'cov':>8}"  # the time with --coverage and its ratio
    print(header)

    saved = {}
    status = 0
    for name in programs:
        path = os.path.join(BENCH_DIR, name + ".py")
        ly, ly_out = median_time([args.lython, "rvm", "--file", path], args.repeat)
        line = f"{name:<20}"
        if ly is None:
            print(f"{line}{'FAILED':>10}\n{ly_out}")
            status = 1
            continue
        saved[name] = ly
        line += f"{ly:>9.3f}s"
        if before:
            if name in before:
                line += f"{before[name]:>9.3f}s{before[name] / ly:>8.2f}x"
            else:
                line += f"{'-':>10}{'-':>9}"
        if not args.no_python:
            py, py_out = median_time([args.python, path], args.repeat)
            if py is None:
                line += f"{'FAILED':>10}"
            else:
                line += f"{py:>9.3f}s{ly / py:>7.2f}x"
                if py_out != ly_out:
                    line += "  OUTPUT DIFFERS"
                    status = 1
        if args.coverage:
            cmd = [args.lython, "rvm", "--file", path]
            if COVERAGE_FLAG:
                cmd.insert(1, "--coverage")
            cov, report = coverage_run(cmd, args.repeat)
            if cov is None:
                line += f"{'FAILED':>10}\n{report}"
                status = 1
            else:
                saved[name + ".cov"] = cov
                line += f"{cov:>9.3f}s{cov / ly:>7.2f}x"
        print(line, flush=True)

    if args.coverage:
        ratios = [saved[n + ".cov"] / saved[n] for n in programs if n in saved and n + ".cov" in saved]
        if ratios:
            print("coverage overhead: median {:.2f}x, worst {:.2f}x".format(statistics.median(ratios), max(ratios)))
        if not COVERAGE_FLAG:
            print("note: COVERAGE_FLAG is False, both columns are timed without --coverage")

    if args.save:
        with open(args.save, "w") as f:
            json.dump(saved, f, indent=2)
    return status


if __name__ == "__main__":
    sys.exit(main())
