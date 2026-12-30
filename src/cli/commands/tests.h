#pragma once

#include "cli/command.h"

namespace lython {

// Run python files with the register VM and report their coverage
//
//   lython tests [--coverage[=text|lcov|json|annotate]] [--cov-include GLOB] [--cov-omit GLOB]
//                [files or directories...]
//
// Each file runs in its own rvm::VM, all of them share one coverage: the report is the merged one.
// The files are the ones given, or every `.py` of the directories given (not recursive). This is
// a runner, not a unittest framework: a file is a program, its output is the program's output.
//
struct TestsCmd: public Command {
    TestsCmd(String name = "tests"): Command(name) {}

    virtual argparse::ArgumentParser* parser();
    virtual int                       main(argparse::ArgumentParser const& args);
};

}  // namespace lython