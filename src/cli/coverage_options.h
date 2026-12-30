#pragma once

//
// The coverage options of the command line (`lython rvm --coverage`, `lython tests --coverage`)
//
// The ticket spells the report as `--coverage=lcov`, and argparse has no option with an `=`
// value: the tokens that carry one are read off the command line of the process (Command::argv,
// cli.cpp) before the parser sees them, by both commands. What argparse can parse is registered
// as well (`--coverage`, `--coverage-report`, `--cov-include`, `--cov-omit`), so the two
// spellings work; the option given last is the one that counts.
//
//   --coverage            measure, the text report
//   --coverage=lcov       measure, the lcov report
//   --coverage-report x   the same, the format as a separate option
//   --cov-include x       a glob of the files the report shows (repeatable)
//   --cov-omit x          a glob of the files the report leaves out (repeatable)
//
#include <argparse/argparse.hpp>

#include <string>
#include <vector>

namespace lython {

struct CoverageOptions {
    bool                     measure = false;  // --coverage was given
    std::string              format  = "text";
    std::vector<std::string> include;
    std::vector<std::string> omit;
};

// the coverage options of `argv`, the tokens they take out of it erased. Throws
// std::invalid_argument for an option with no value
CoverageOptions read_coverage_options(std::vector<std::string>& argv);

// the format of a report: an unknown name throws std::invalid_argument
std::string coverage_format(std::string const& name);

// the options argparse parsed of the four options above, merged into `options` (the ones given
// on the command line win: they are read first and argparse only fills what they left)
void merge_coverage_args(const argparse::ArgumentParser& args, CoverageOptions& options);

}  // namespace lython