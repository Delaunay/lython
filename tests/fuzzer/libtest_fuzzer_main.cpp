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
//                      (`fuzzer -r a.path -r b.path expr constant`). The generation limits
//                      of the saved program are read back from its file, so a failure saved
//                      with -d / -b replays with the same ones; -d / -b on the command line
//                      override them, wherever they are (`-r a.path -d 3` == `-d 3 -r a.path`)
//      -p              accepted and ignored: the decision path is always printed
//      -l              list the available rules
//      --check         parse, analyse (sema) and run each sample instead of printing it:
//                      print `ok` or the first diagnostic of each program and write the
//                      failures to -o (the manual triage of the generator, see docs/fuzzing.rst)
//      --mutations     the generate-then-break sweep of tests/fuzz_test.cpp (FUZZ_mutations)
//                      from the command line: break each sample one way at a time and print
//                      the diagnostic of each mutant. `--list` names the mutations a sample has
//                      the shape of instead of applying them, which is how the seeds of the
//                      sweep are chosen (`--list` walks the seeds -n names, from -s)
//
//  Examples:
//      fuzzer module -n 100 -o out/       # 100 random python files
//      fuzzer expr -n 10 -s 42            # 10 reproducible expressions
//      fuzzer module -n 100 -s 1 --check  # 100 programs, what lython does with them
//      fuzzer typed_program --mutations --list -n 40   # which seed has which mutation
//
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include "fuzz_harness.h"
#include "fuzz_mutate.h"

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

// a decision path: commas, or a `<name>.path` file holding them (a file is recognised by its
// `/`, its `.path` suffix or a second line holding the generation limits of the program)
static std::vector<int> parse_path(Str const& arg, bool* is_file = nullptr) {
    std::vector<int> path;
    std::string      text(arg.data(), arg.size());
    bool file = arg.find('/') != Str::npos || text.find(".path") != std::string::npos;
    if (!file) {
        // a bare comma list has no newline; a saved file does (the limits of the program)
        file = text.find('\n') != std::string::npos;
    }
    if (is_file != nullptr) {
        *is_file = file;
    }
    if (file) {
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
                 " [-p] [-l] [--check] [--mutations] [--list] [--seeds]\n";
}

// the generate-then-break sweep from the command line: each sample is broken one way at a time
// and the diagnostic of every mutant is printed. `--list` only names the mutations a sample has
// the shape of, which is how the seeds of FUZZ_mutations are chosen. Returns 0 when every
// mutant of every sample gave the diagnostic it names, 1 otherwise
static int mutate(Str const& rule, unsigned seed, int max_depth, int budget,
                  bool list_only) {
    Program program = fuzz::generate_program(String(rule), seed, max_depth, budget);

    if (list_only) {
        // the shape of the sample: which mutations it has the shape of, and whether it is a
        // base to break at all (a sample that is not clean is skipped by the sweep)
        Outcome clean = fuzz::analyse(program);
        std::cout << rule << " #" << seed << (clean.diagnostics.empty() ? " clean" : " NOT CLEAN")
                  << ":";
        for (Mutant const& mutant: fuzz::mutate(program)) {
            std::cout << (mutant.applied ? " +" : " -")
                      << String(mutant.kind.data(), mutant.kind.size());
        }
        std::cout << "\n";
        return 0;
    }

    Outcome clean = fuzz::analyse(program);
    if (!clean.diagnostics.empty()) {
        // a base that is not clean is not a base to break: the sweep checks it first
        std::cout << "SKIP " << rule << " #" << seed << " the base is not clean: "
                  << clean.code << " line " << clean.lineno << ": " << clean.message << "\n";
        return 0;
    }

    int bad = 0;
    for (Mutant const& mutant: fuzz::mutate(program)) {
        if (!mutant.applied) {
            // the sample has no line of the shape the mutation needs
            continue;
        }

        Outcome o = fuzz::analyse_text(mutant.code);
        bool    ok = (!o.parsed || !o.diagnostics.empty()) && o.code == mutant.code_expected;
        if (ok && !fuzz::parser_record(mutant.code_expected)) {
            if (mutant.line > 0) {
                // the record is on the line the mutation touched, in the mutated program
                ok = o.lineno == mutant.line;
            } else {
                // the mutation cannot know the line of the record (`delete_definition`): the
                // record is a line of the mutant that names the name the definition left
                // undefined
                std::string mutant_text(mutant.code.data(), mutant.code.size());
                int lines =
                    1 + int(std::count(mutant_text.begin(), mutant_text.end(), '\n'));
                std::string text(o.message.data(), o.message.size());
                std::string want = std::string("name '")
                                 + std::string(mutant.name.data(), mutant.name.size()) + "'";
                ok = o.lineno > 0 && o.lineno <= lines && text.find(want) != std::string::npos;
            }
        }
        if (ok && mutant.fragment.size() > 0) {
            std::string text(o.message.data(), o.message.size());
            std::string want(mutant.fragment.data(), mutant.fragment.size());
            ok = text.find(want) != std::string::npos;
        }
        std::cout << (ok ? "ok   " : "FAIL ") << rule << " #" << seed << " "
                  << String(mutant.kind.data(), mutant.kind.size()) << " "
                  << String(mutant.code_expected.data(), mutant.code_expected.size()) << " line "
                  << mutant.line << " -> " << (o.parsed ? "sema " : "parse ") << o.code << " line "
                  << o.lineno << ": " << o.message << "\n";
        if (!ok) {
            bad++;
        }
    }
    return bad;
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

    if (!analysis.diagnostics.empty()) {
        // the parser rejected it, or sema did: the first record, with its stable code
        std::cout << "FAIL " << rule << " #" << seed << (analysis.parsed ? " sema " : " parse ")
                  << analysis.code << " line " << analysis.lineno << ": " << analysis.message << "\n";
    } else if (!execution.ran) {
        // it parsed and analysed, the register VM raised: its own error text
        std::cout << "FAIL " << rule << " #" << seed << " run: " << execution.error << "\n";
    } else {
        std::cout << "ok   " << rule << " #" << seed << "\n";
        return 0;
    }

    if (output_dir.empty()) {
        return 1;
    }

    std::error_code ec;
    std::filesystem::create_directories(std::string(output_dir.data(), output_dir.size()), ec);

    String note = analysis.diagnostics.empty()
                          ? String("run error")
                          : (analysis.parsed ? String("sema error") : String("parse error"));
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
    // were -d / -b given on the command line? They override the limits a saved program was
    // generated with (read back from its file by `-r`)
    bool                 depth_given  = false;
    bool                 budget_given = false;
    Str                  output_dir   = "";
    bool                 replay       = false;
    bool                 do_check     = false;
    bool                 do_mutate    = false;
    bool                 list_only    = false;
    // one decision path per `-r`, matched to the rules in order. The generation limits of each
    // entry are resolved after the argument loop: `-d` / `-b` override the limits of a saved
    // program wherever they are on the command line, before or after its `-r`
    struct Replay {
        std::vector<int> path;
        std::string      file;  // empty for a bare comma list
        int              max_depth = 10;
        int              budget    = 250;
    };
    std::vector<Replay> replay_paths;
    size_t              replay_slot = 0;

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
        } else if (arg == "--mutations") {
            do_mutate = true;
        } else if (arg == "--list") {
            list_only = true;
        } else if (arg == "-n" && has_value) {
            count = std::atoi(argv[++i]);
        } else if (arg == "-s" && has_value) {
            seed = unsigned(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg == "-d" && has_value) {
            max_depth = std::atoi(argv[++i]);
            depth_given = true;
        } else if (arg == "-b" && has_value) {
            budget = std::atoi(argv[++i]);
            budget_given = true;
        } else if (arg == "-o" && has_value) {
            output_dir = argv[++i];
        } else if (arg == "-r" && has_value) {
            replay       = true;
            Str                value   = argv[++i];
            bool               is_file = false;
            std::vector<int>   path    = parse_path(value, &is_file);
            Replay entry{path, ""};
            if (is_file) {
                // the limits a saved program was generated with are read back after the loop,
                // so that a `-d` / `-b` coming after this `-r` still overrides them
                entry.file = std::string(value.data(), value.size());
            }
            replay_paths.push_back(entry);
        } else if (arg == "-p") {
            // accepted and ignored: the decision path is always printed now
        } else if (is_rule(arg)) {
            selected.push_back(arg);
        } else {
            std::cerr << "Unknown rule or option: " << arg << "\n";
            usage(argv[0]);
            return 1;
        }
    }

    // the limits of each replayed program: the command line first, then the ones its file
    // saved, then the defaults
    for (Replay& entry: replay_paths) {
        fuzz::Limits limits = entry.file.empty()
                                      ? fuzz::Limits{max_depth, budget}
                                      : fuzz::read_limits(String(entry.file.data(), entry.file.size()));
        entry.max_depth = depth_given ? max_depth : limits.max_depth;
        entry.budget    = budget_given ? budget : limits.budget;
    }

    if (selected.empty()) {
        for (Str const& name: rule_names()) {
            selected.push_back(name);
        }
    }

    if (do_mutate) {
        // the same, one rule at a time
        if (replay) {
            std::cerr << "--mutations does not replay: give it the rule and the seed of the "
                         "sample\n";
            return 1;
        }
        int bad = 0;
        int walked = 0;
        for (Str const& rule: selected) {
            for (int i = 0; i < count; i++) {
                bad += mutate(rule, seed + unsigned(i), max_depth, budget, list_only);
                walked++;
            }
        }
        if (!list_only) {
            std::cout << walked << " sample(s) walked\n";
        }
        std::cout << bad << " mutant(s) did not give the diagnostic they name\n";
        return bad > 0 ? 1 : 0;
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
                if (slot < replay_paths.size()) {
                    Replay const& entry = replay_paths[slot];
                    program = fuzz::replay_program(String(rule), entry.path, entry.max_depth,
                                                   entry.budget);
                } else {
                    program = Program{};
                }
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