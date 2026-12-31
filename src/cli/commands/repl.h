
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
        // python's -O / -OO, like `lython rvm`. `-OO` is registered on its own: argparse would
        // otherwise read it as two `-O`
        p->add_argument("-O")
            .help("optimize the code: the assert statements are left out and __debug__ is false "
                  "(python's -O)")
            .default_value(false)
            .implicit_value(true);
        p->add_argument("-OO")
            .help("optimize the code like -O (python's -OO; the docstrings are kept for now)")
            .default_value(false)
            .implicit_value(true);
        return p;
    }

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython