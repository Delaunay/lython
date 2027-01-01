#pragma once

#include "cli/command.h"

namespace lython {

// lython lint <file> [--ast] [--bindings] [--quiet] [--json] [--strict] [--verbose] [--no-logs]
// [--ast-json] [--ast-json-pretty]
//
// Parse + semantic analysis of a file, print its diagnostics (the records of src/diagnostics.h,
// as text or as one JSON document with --json).
// Returns 1 if the file has diagnostics that stop the program: an error, or a warning with
// --strict (nothing emits a warning yet).
//
// The logs of the compiler (the tokens the parser traces, the modules of lib/ sema reads) go to
// stdout, where the diagnostics are printed: they are off unless --verbose, and --no-logs keeps
// them off even with --verbose.
//
// --ast-json writes the AST of the file as the JSON document of src/ast_json.h (one object per
// node: its stable id, its kind, its range, the type sema gave it, its fields), --ast-json-pretty
// the same indented; it goes to stdout and nothing else does, so the document is the whole output
// (`lython lint --ast-json file.py > ast.json`). A file that does not parse has no document: the
// error of the parser goes to stderr and the run fails with 1. --ast-json and --json together are
// refused (the diagnostics have nowhere to go): the run fails with 2.
struct LinterCmd: public Command {
    LinterCmd(): Command("lint") {}

    virtual argparse::ArgumentParser* parser();

    virtual int main(argparse::ArgumentParser const& args);
};

}  // namespace lython
