#include "cli/coverage_options.h"

#include <argparse/argparse.hpp>

#include <algorithm>
#include <stdexcept>

namespace lython {

namespace {

// the option `flag` and the token after it, taken out of `argv`
void take_pair(std::vector<std::string>& argv, std::size_t at, std::string const& flag, std::string& value) {
    if (at + 1 >= argv.size()) {
        throw std::invalid_argument(flag + " expects a value");
    }
    value = argv[at + 1];
    argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at),
               argv.begin() + static_cast<std::ptrdiff_t>(at) + 2);
}

std::size_t const COV_INCLUDE  = 14;       // "--cov-include="
std::size_t const COV_OMIT     = 11;       // "--cov-omit="

}  // namespace

CoverageOptions read_coverage_options(std::vector<std::string>& argv) {
    CoverageOptions options;
    // the tokens the command takes: every one of them is erased, so the parser never sees the
    // `=` spellings of the ticket (`lython tests --coverage=lcov` would otherwise read `lcov`
    // as a second positional of the command)
    std::vector<std::string> taken;
    for (std::size_t at = 0; at < argv.size();) {
        std::string const& token = argv[at];
        std::string        value;
        // the subcommand and the tokens before it are not ours: `lython tests --coverage=lcov`
        // starts with `tests`, `lython rvm --file x.py --coverage` with `rvm` and `--file`. They
        // are skipped, not taken: the option after a path is still the option of the command
        if (token.empty() || token[0] != '-') {
            at += 1;
            continue;
        }
        if (token == "--coverage") {
            taken.push_back(argv[at]);
            argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
            options.measure = true;
            continue;
        }
        if (token == "--coverage-report" || token == "--cov-include" || token == "--cov-omit") {
            take_pair(argv, at, token, value);
            taken.push_back(token);
            taken.push_back(value);
            if (token == "--coverage-report") {
                options.measure = true;
                options.format  = value;
            } else if (token == "--cov-include") {
                options.include.push_back(value);
            } else {
                options.omit.push_back(value);
            }
            continue;
        }
        std::size_t const equal = token.find('=');
        if (equal != std::string::npos && token.compare(0, equal, "--coverage") == 0) {
            // `--coverage=lcov`: the option and its value are one token, the parser never sees it
            value = token.substr(equal + 1);
            taken.push_back(token);
            argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
            options.measure = true;
            options.format  = value;
            continue;
        }
        // a token that only starts with `--coverage` is another option of the command
        // (`--coverage-report`): it is not this one
        if (token.compare(0, 10, "--coverage") == 0 && token.size() > 10 && token[10] != '=') {
            at += 1;
            continue;
        }
        if (token.compare(0, COV_INCLUDE, "--cov-include=") == 0) {
            taken.push_back(token);
            options.include.push_back(token.substr(COV_INCLUDE));
            argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
            continue;
        }
        if (token.compare(0, COV_OMIT, "--cov-omit=") == 0) {
            taken.push_back(token);
            options.omit.push_back(token.substr(COV_OMIT));
            argv.erase(argv.begin() + static_cast<std::ptrdiff_t>(at));
            continue;
        }
        at += 1;
    }
    // the tokens the command must not see: erased from the copy it keeps (Command::argv), so the
    // command itself can read them and the parser is not given them
    for (std::string const& token: taken) {
        argv.erase(std::remove(argv.begin(), argv.end(), token), argv.end());
    }
    return options;
}

std::string coverage_format(std::string const& name) {
    if (name.empty() || name == "text") {
        return "text";
    }
    if (name == "lcov" || name == "json" || name == "annotate") {
        return name;
    }
    throw std::invalid_argument("--coverage expects text, lcov, json or annotate: " + name);
}

void merge_coverage_args(const argparse::ArgumentParser& args, CoverageOptions& options) {
    if (args.is_used("--coverage")) {
        options.measure = true;
    }
    if (args.is_used("--coverage-report")) {
        std::string const format = args.get<std::string>("--coverage-report");
        if (!format.empty()) {
            options.measure = true;
            options.format  = format;
        }
    }
    for (std::string const& glob: args.get<std::vector<std::string>>("--cov-include")) {
        options.include.push_back(glob);
    }
    for (std::string const& glob: args.get<std::vector<std::string>>("--cov-omit")) {
        options.omit.push_back(glob);
    }
}

}  // namespace lython