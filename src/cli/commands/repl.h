
#pragma once

#include "cli/command.h"

namespace lython {
struct ReplCmd: public Command {
    // Read Eval Print Loop
    ReplCmd(): Command("repl") {}

    virtual argparse::ArgumentParser* parser() {
        argparse::ArgumentParser* p = new_parser();
        p->add_argument("--stdlib")
            .help("the directory of the standard library (default: library.h, $LYTHONHOME)")
            .default_value(std::string(""));
        p->add_argument("--no-stdlib")
            .help("run without the standard library: the VM core only")
            .default_value(false)
            .implicit_value(true);
        return p;
    }

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython