#pragma once

#include "cli/command.h"

namespace lython {

// Execute a file with the register VM
//
//   lython rvm --file script.py [--dis] [--lowered] [--stats]
//
// The sandbox (src/rvm/limits.h): --sandbox (no capability, the modules that touch the OS
// refused), --allow=<list> / --deny=<list> (the capabilities, 'all'), --root=<dir>, and the hard
// limits --steps, --memory, --time, --max-output, --max-depth. --stop-reason prints
// 'stopped: <reason>' on stderr when the run did not finish. Without --sandbox and without
// --allow the VM keeps every capability, as before.
//
struct RegisterVMCmd: public Command {
    RegisterVMCmd();

    virtual argparse::ArgumentParser* parser();
    virtual int                       main(argparse::ArgumentParser const& args);
};

}  // namespace lython
