#pragma once

//
// The options of the dial on the command line (`lython lint`, `lython fmt`, `lython complexity`,
// `lython mcp`, `lython tests`): `--mode`, `--enable-code`, `--disable-code`, `--feature`,
// `--python`, `--no-pyproject` (docs/mode.rst).
//
// The ticket spells some of them with an `=` value (`--mode=python`) and argparse has no option
// with an `=` value: the tokens that carry one are read off the command line of the process
// (Command::argv, cli.cpp) before the parser sees them -- the same mechanism as the coverage
// options (cli/coverage_options.h), copied and not reinvented. The commands register the options
// argparse can parse with `add_mode_arguments` and merge what it parsed with `merge_mode_args`.
//
//   --mode python|gradual|lython   how much of the analysis runs
//   --enable-code E-type-arity     report a code whatever the mode is (repeatable)
//   --disable-code E-lython-redeclared   drop a code whatever the mode is (repeatable)
//   --feature xml                  the lython extension the file uses (repeatable)
//   --python src                   a source root the imports are looked up in (repeatable)
//   --no-pyproject                 do not read the pyproject.toml of the project
//
#include "mode.h"

#include <argparse/argparse.hpp>

#include <string>
#include <vector>

namespace lython {

struct ModeOptions {
    // the mode the command line named (`--mode`), `has_mode` false when it named none
    Mode mode     = Mode::Lython;
    bool has_mode = false;
    // the codes the command line enabled and dropped (repeatable)
    std::vector<std::string> enable;
    std::vector<std::string> disable;
    // the features the command line named (repeatable)
    std::vector<std::string> features;
    // the source roots the command line named (repeatable)
    std::vector<std::string> python_paths;
    // `--no-pyproject`: the pyproject.toml of the project is not read
    bool no_pyproject = false;
};

// the options of the dial argparse can parse: every command that carries the dial registers them
void add_mode_arguments(argparse::ArgumentParser* parser);

// the options of the dial of one command: the `=` spellings and the tokens argparse has no option
// for are read off `argv` (Command::argv), the ones argparse parsed are merged into them.
// Throws std::invalid_argument for an option with no value or an unknown mode: the commands report
// it the way cli.cpp reports an option it cannot parse (exit status 2)
ModeOptions read_command_mode(std::vector<std::string> const& argv,
                              argparse::ArgumentParser const& args);

// the dial options of `argv`, the tokens they take out of it erased. Throws
// std::invalid_argument for an option with no value or an unknown mode
ModeOptions read_mode_options(std::vector<std::string>& argv);

// the options argparse parsed of the ones above, merged into `options` (the ones given on the
// command line win: they are read first and argparse only fills what they left)
void merge_mode_args(const argparse::ArgumentParser& args, ModeOptions& options);

// the options of a file, in the order the dial resolves them (docs/mode.rst): the extension of
// the file, the pyproject.toml of its project (unless `--no-pyproject`), the `# lython:` pragma of
// the file and the command line on top. `use_pragma` reads the `# lython:` pragma of the file too,
// for the commands that do not parse it (the ones that do read it in Parser::parse_module).
// `fallback` is the mode the command asks for when the command line names none and nothing else
// does: an empty string asks for none and the mode of the file decides
AnalysisOptions resolve_options(String const& path, ModeOptions const& command_line,
                               bool use_pragma = false, String const& fallback = String());

}  // namespace lython