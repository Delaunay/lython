#pragma once

#include "cli/command.h"

namespace lython {

// lython lint <file> [--ast] [--bindings] [--quiet]
//
// Parse + semantic analysis of a file, print the diagnostics.
// Returns 1 if the file has parsing or semantic errors.
struct LinterCmd: public Command {
    LinterCmd(): Command("lint") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython
