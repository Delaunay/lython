
#pragma once

#include "../dtypes.h"

#include <argparse/argparse.hpp>
#include <memory>

namespace lython {

using ArgumentParser = Unique<argparse::ArgumentParser>;

struct Command {
    const String   name;
    ArgumentParser args;

    Command(String name_): name(name_) {}

    virtual ~Command() {}

    argparse::ArgumentParser* new_parser() {
        args = std::make_unique<argparse::ArgumentParser>(
            name.c_str(), "", argparse::default_arguments::help);
        return args.get();
    }

    virtual argparse::ArgumentParser* parser() { return nullptr; }

    // the command line of this subcommand, as the process sees it (argv[0] is the subcommand
    // itself): the commands whose options argparse's `remaining` would swallow read them here
    int exec(int argc, char const* const* argv) {
        if (!args) {
            return -1;
        }
        return main(argc, argv);
    }

    virtual int main(argparse::ArgumentParser const& args) { return 0; };
    virtual int main(int argc, char const* const* argv) { return main(*args.get()); };
};

}  // namespace lython