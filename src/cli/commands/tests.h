#pragma once

#include "cli/command.h"

namespace lython {

// Run the tests of lython programs: no pytest, no unittest, the register VM. Both kinds of test
// are collected and run by this one command: the `test_*` functions of the test files, and the
// doctests -- the `>>>` examples of the docstrings of every source file under the paths and the
// `>>>` blocks of its .rst / .md documents.
//
//   lython tests [paths...] [-k <substring>] [-x] [-v] [--strict] [--no-stdlib]
//
// Discovery walks the paths given (default: the current directory) and collects the files
// `test_*.py` and `*_test.py`, then, in each of them, the module level functions `test_*` and
// the methods `test_*` of the classes `Test*` that have no `__init__`. `setup_module` /
// `teardown_module` and the `setup` / `teardown` methods of a class are run around the tests
// they belong to. The same walk also collects the doctests of the `*.py` / `*.ly` files (their
// docstrings) and of the `*.rst` / `*.md` files under the paths; the standard library is never
// doctested.
//
// The id of a doctest is `pkg/mod.py::mod.Class.method[doctest]` for a docstring and
// `docs/x.rst[doctest:42]` for a block of a document (42 is the file line of its first `>>>`).
// They are tests of the same run: `-k doctest` runs the examples and none of the test functions,
// `-x`, `-v` and `--strict` apply to them as they do to the rest, and a block whose examples are
// all `# doctest: +SKIP` is skipped.
//
// Each test file gets its own VM, so the state of one file can not leak into another. A test
// passes when it returns, fails on an AssertionError and errors on any other exception. A
// file the compiler rejects (a syntax error, a sema error with --strict) is reported against
// the file and the other files still run.
//
// Exit status: 0 every test passed, 1 a test failed or errored, 2 a path could not be read or
// an option is wrong, 5 no test was found (like pytest). A file that could not be collected is
// an errored test of its own (status 1), reported against the file.
//
// `lython test` is the same command under a second name (cli.cpp registers two instances).
//
// The coverage (src/rvm/coverage.h): --coverage measures the lines and the branches of the run
// and prints the report on stdout, after the summary of the tests. Every test file runs in its
// own VM (as always) and they all share one Coverage, so the report holds the files of every
// VM merged by line and by branch. --coverage=<report> / --coverage-report <report> pick the
// format (text, lcov, json, annotate) and --cov-include / --cov-omit the files it shows; they are
// read off the command line before argparse (cli/commands/rvm.cpp, coverage_options).
//
struct TestsCmd: public Command {
    TestsCmd(String name = "tests"): Command(name) {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython