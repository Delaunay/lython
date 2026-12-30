#pragma once

#include "cli/command.h"

namespace lython {

// lython complexity [paths...] [--min N] [--max N] [--json]
//
// The cyclomatic complexity of every function and method of the files (or of the directories
// given): one record per FunctionDef, per nested function, per method and per lambda, with its
// qualified name, its location, its complexity, its length and its rank (src/ast/complexity.h).
// The table is sorted by complexity, the most complex first.
//
//   --min N   show only the functions of complexity N and above
//   --max N   exit 1 when any function is above N (for CI)
//   --json    one JSON object per function instead of the table
//
// The pass is independent of this command: a lint rule could call `function_complexity` too.
struct ComplexityCmd: public Command {
    ComplexityCmd(): Command("complexity") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython