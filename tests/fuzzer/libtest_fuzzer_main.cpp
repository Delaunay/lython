//
// Python grammar fuzzer
//
//  Usage: fuzzer [rule...] [options]
//
//      rule            grammar rule(s) to generate (default: all rules)
//      -n <count>      number of samples per rule          (default: 1)
//      -s <seed>       seed of the first sample, sample i uses seed + i
//      -d <depth>      max rule nesting before only cheapest choices are made
//      -b <budget>     max number of tokens before only cheapest choices are made
//      -o <dir>        write each sample to <dir>/<rule>_<i>.py instead of stdout
//      -r <path>       replay a decision path (comma separated ints, a `<name>.path` file)
//                      instead of generating: the same program comes back whatever -s is.
//                      With several rules the paths are matched to them in order, one each
//                      (`fuzzer -r a.path -r b.path expr constant`)
//      -l              list the available rules
//      --check         parse, analyse (sema) and run each sample instead of printing it:
//                      print `ok` or the first diagnostic of each program and write the
//                      failures to -o (the manual triage of the generator, see docs/fuzzing.rst)
//
//  Examples:
//      fuzzer module -n 100 -o out/       # 100 random python files
//      fuzzer expr -n 10 -s 42            # 10 reproducible expressions
//      fuzzer module -n 100 -s 1 --check  # 100 programs, what lython does with them
//
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

#include "fuzz_harness.h"

// the grammar is named one by one: its `Array` / `Str` aliases and its `String`, `Keyword`,
// `Optional` nodes clash with the ones of the AST the diagnostics of the harness come from
#include "libtest_fuzzer.h"

using namespace lython;
using namespace lython::fuzz;

namespace g = lython::grammar;
using g::Str;

// the rules are the ones of the harness (fuzz_harness.cpp), which is the grammar of
// libtest_fuzzer.h: `--check` generates them through the harness, `-l` lists them
static std::vector<Str> const& rule_names() {
    static std::vector<Str> names = [] {
        std::vector<Str> out;
        for (String const& name: fuzz::rules()) {
            out.push_back(Str(name.data(), name.size()));
        }
        return out;
    }();
    return names;
}

static bool is_rule(Str const& name) {
    for (Str const& known: rule_names()) {
        if (name == known) {
            return true;
        }
    }
    return false;
}

// a decision path: commas, or a `<name>.path` file holding them
static std::vector<int> parse_path(Str const& arg) {
    std::vector<int> path;
    std::string      text(arg.data(), arg.size());
    if (arg.find('/') != Str::npos || text.find(".path") != std::string::npos) {
        std::ifstream file(text);
        if (!file) {
            std::cerr << "Could not open " << text << "\n";
            exit(1);
        }
        std::getline(file, text);
    }

    std::stringstream ss(text);
    Str               item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) {
            path.push_back(std::atoi(item.c_str()));
        }
    }
    return path;
}

static void usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " [rule...] [-n count] [-s seed] [-d depth] [-b budget] [-o dir] [-r path]"
                 " [-l] [--check]\n";
}

// parse + sema + run one program, print what lython did with it, save the failures.
// Returns 0 when the program is fine, 1 when it failed, -1 when the failure could not be saved.
static int check(Str const& rule, unsigned seed, int max_depth, int budget, Str const& output_dir) {
    Program         program  = fuzz::generate_program(String(rule), seed, max_depth, budget);
    Outcome         analysis = fuzz::analyse(program);
    Outcome         execution;
    if (analysis.parsed) {
        execution = fuzz::run(program);
    }

    if (!analysis.parsed) {
        Diagnostic const& first = analysis.diagnostics.front();
        std::cout << "FAIL " << rule << " #" << seed << " parse " << first.code << " line "
                  << first.range.lineno << ": " << first.message << "\n";
    } else if (!execution.ran) {
        std::cout << "FAIL " << rule << " #" << seed << " run: " << execution.error << "\n";
    } else {
        std::cout << "ok   " << rule << " #" << seed << "\n";
        return 0;
    }

    if (output_dir.empty()) {
        return 1;
    }

    String note = analysis.parsed ? String("run error") : String("parse error");
    String name = String(rule) + String("_") + String(std::to_string(seed).c_str());
    if (!fuzz::save_failure(String(output_dir.data(), output_dir.size()), name, program, note)) {
        std::cerr << "Could not write the failure to " << output_dir << "\n";
        return -1;
    }
    return 1;
}

int main(int argc, const char* argv[]) {
    std::vector<Str> selected;

    int                  count      = 1;
    unsigned             seed       = std::random_device()();
    int                  max_depth  = 10;
    int                  budget     = 250;
    Str                  output_dir = "";
    bool                 replay     = false;
    bool                 do_check   = false;
    // one decision path per `-r`, matched to the rules in order
    std::vector<std::vector<int>> replay_paths;
    size_t                        replay_slot = 0;

    for (int i = 1; i < argc; i++) {
        Str  arg       = argv[i];
        bool has_value = i + 1 < argc;

        if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "-l") {
            for (Str const& name: rule_names()) {
                std::cout << name << "\n";
            }
            return 0;
        } else if (arg == "--check") {
            do_check = true;
        } else if (arg == "-n" && has_value) {
            count = std::atoi(argv[++i]);
        } else if (arg == "-s" && has_value) {
            seed = unsigned(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg == "-d" && has_value) {
            max_depth = std::atoi(argv[++i]);
        } else if (arg == "-b" && has_value) {
            budget = std::atoi(argv[++i]);
        } else if (arg == "-o" && has_value) {
            output_dir = argv[++i];
        } else if (arg == "-r" && has_value) {
            replay       = true;
            replay_paths.push_back(parse_path(argv[++i]));
        } else if (is_rule(arg)) {
            selected.push_back(arg);
        } else {
            std::cerr << "Unknown rule or option: " << arg << "\n";
            usage(argv[0]);
            return 1;
        }
    }

    if (selected.empty()) {
        for (Str const& name: rule_names()) {
            selected.push_back(name);
        }
    }

    if (do_check) {
        // one rule at a time: the rules are memoized in the process wide Forest, and the
        // programs are generated one after the other (no thread generates at the same time)
        if (replay) {
            std::cerr << "--check does not replay: give it the rule and the seed of the sample\n";
            return 1;
        }
        int failures = 0;
        int unsaved  = 0;
        for (Str const& rule: selected) {
            for (int i = 0; i < count; i++) {
                int result = check(rule, seed + unsigned(i), max_depth, budget, output_dir);
                if (result < 0) {
                    unsaved++;
                } else if (result > 0) {
                    failures++;
                }
            }
        }
        std::cout << failures << " failure(s)\n";
        if (unsaved > 0) {
            std::cout << unsaved << " failure(s) not saved\n";
            return 1;
        }
        return failures > 0 ? 1 : 0;
    }

    for (Str const& rule: selected) {
        for (int i = 0; i < count; i++) {
            unsigned  sample_seed = seed + unsigned(i);
            Program   program;
            if (replay) {
                // the decision path of a saved failure: the same program comes back whatever the
                // seed is. The paths are matched to the rules in order, one each: `-r a -r b` with
                // `fuzzer expr constant` replays a of expr and b of constant
                size_t slot = replay_slot++;
                program = slot < replay_paths.size()
                              ? fuzz::replay_program(String(rule), replay_paths[slot])
                              : Program{};
            } else {
                program = fuzz::generate_program(String(rule), sample_seed, max_depth, budget);
            }

            Str code(program.code.data(), program.code.size());
            if (code.empty()) {
                continue;
            }

            std::stringstream header;
            // the seed of the sample when it was generated, the path when it is replayed
            // (a replayed program does not depend on the seed)
            if (replay) {
                header << "# rule: " << rule << " (replayed)\n";
            } else {
                header << "# rule: " << rule << " seed: " << sample_seed << "\n";
            }
            String path = fuzz::path_to_string(program.path);
            header << "# path: " << String(path.data(), path.size()) << "\n";

            // the program is written as it was generated, so that `fuzzer -r` gives back
            // exactly the file `fuzzer -o` wrote
            if (output_dir.empty()) {
                std::cout << header.str() << code;
            } else {
                Str file = output_dir + "/" + rule + "_" + std::to_string(i) + ".py";
                std::ofstream out(file);
                if (!out) {
                    std::cerr << "Could not open " << file << "\n";
                    return 1;
                }
                out << header.str() << code;
            }
        }
    }

    return 0;
}