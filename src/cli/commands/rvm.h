#pragma once

#include "cli/command.h"

namespace lython {

// Execute a file with the register VM
//
//   lython rvm --file script.py [--dis] [--lowered] [--stats] [--coverage[=report]]
//
// The sandbox (src/rvm/limits.h): --sandbox (no capability, the modules that touch the OS
// refused), --allow=<list> / --deny=<list> (the capabilities, 'all'), --root=<dir>, and the hard
// limits --steps, --memory, --time, --max-output, --max-depth. --stop-reason prints
// 'stopped: <reason>' on stderr when the run did not finish. Without --sandbox and without
// --allow the VM keeps every capability, as before.
//
// The coverage (src/rvm/coverage.h): --coverage measures the lines and the branches of the run
// and prints the report on stdout, after the output of the program. `--coverage=<report>` and
// `--coverage-report <report>` pick the format: text (the summary of the ticket), lcov (an LCOV
// tracefile), json (a document) or annotate (the source with the coverage.py prefixes).
// --cov-include / --cov-omit are repeatable globs of the files the report shows; the standard
// library and the pseudo files (<string>, <stdin>, <thread>, ...) are left out by default.
//
struct RegisterVMCmd: public Command {
    RegisterVMCmd();

    virtual argparse::ArgumentParser* parser();
    virtual int                       main(argparse::ArgumentParser const& args);
};

}  // namespace lython
