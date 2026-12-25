#!/usr/bin/env python3
"""Run the benchmarks of tests/bench with lython and CPython and print the wall times.

Not part of ctest (timings are noisy): run it by hand on an optimized build, e.g.

    cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo -DNO_LLVM=1 ... && ninja lython
    python3 scripts/bench.py --lython build/bin/lython

Each program runs --repeat times, the median wall time is reported. The output of lython must be
the output of CPython (a mismatch is reported). --save writes the lython times to a json file,
--compare <file> adds a column with the times of an earlier --save (before / after a change).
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


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--lython", default="lython", help="the lython executable")
    parser.add_argument("--python", default="/usr/bin/python3.12", help="the CPython executable")
    parser.add_argument("--repeat", type=int, default=5, help="runs per program (the median is reported)")
    parser.add_argument("--save", help="write the lython times to this json file")
    parser.add_argument("--compare", help="a json file of an earlier --save: show its times too")
    parser.add_argument("--no-python", action="store_true", help="do not run CPython")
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
        print(line, flush=True)

    if args.save:
        with open(args.save, "w") as f:
            json.dump(saved, f, indent=2)
    return status


if __name__ == "__main__":
    sys.exit(main())
