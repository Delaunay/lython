#pragma once

#include "cli/command.h"

namespace lython {

// Execute a file with the register VM
//
//   lython rvm --file script.py [--dis] [--lowered] [--stats]
//
struct RegisterVMCmd: public Command {
    RegisterVMCmd();

    virtual argparse::ArgumentParser* parser();
    virtual int                       main(argparse::ArgumentParser const& args);
};

}  // namespace lython
