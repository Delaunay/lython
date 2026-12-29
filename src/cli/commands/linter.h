#pragma once

#include "cli/command.h"

namespace lython {

// lython lint <file> [--ast] [--bindings] [--quiet] [--json] [--strict] [--verbose]
//
// Parse + semantic analysis of a file, print its diagnostics (the records of src/diagnostics.h,
// as text or as one JSON document with --json).
// Returns 1 if the file has diagnostics that stop the program: an error, or a warning with
// --strict (nothing emits a warning yet).
struct LinterCmd: public Command {
    LinterCmd(): Command("lint") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython
