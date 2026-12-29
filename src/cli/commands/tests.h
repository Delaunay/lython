#pragma once

#include "cli/command.h"

namespace lython {

// Run the tests of lython programs: no pytest, no unittest, the register VM.
//
//   lython tests [paths...] [-k <substring>] [-x] [-v] [--strict] [--no-stdlib]
//
// Discovery walks the paths given (default: the current directory) and collects the files
// `test_*.py` and `*_test.py`, then, in each of them, the module level functions `test_*` and
// the methods `test_*` of the classes `Test*` that have no `__init__`. `setup_module` /
// `teardown_module` and the `setup` / `teardown` methods of a class are run around the tests
// they belong to.
//
// Each test file gets its own VM, so the state of one file can not leak into another. A test
// passes when it returns, fails on an AssertionError and errors on any other exception. A
// file the compiler rejects (a syntax error, a sema error with --strict) is reported against
// the file and the other files still run.
//
// Exit status: 0 every test passed, 1 a test failed or errored, 2 a path could not be read or
// a file could not be collected, 5 no test was found (like pytest).
struct TestsCmd: public Command {
    TestsCmd(): Command("tests") {}

    virtual argparse::ArgumentParser* parser();

    // the options are read from the command line: argparse's `remaining` takes the options
    // that follow the positional as its values
    virtual int main(int argc, char const* const* argv);
};

}  // namespace lython