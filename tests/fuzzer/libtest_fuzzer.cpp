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
//      -r <path>       replay a decision path (comma separated ints)
//      -p              print the decision path of each sample
//      -l              list the available rules
//
//  Examples:
//      fuzzer module -n 100 -o out/       # 100 random python files
//      fuzzer expr -n 10 -s 42            # 10 reproducible expressions
//
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "libtest_fuzzer.h"

using namespace lython;

struct Rule {
    const char* name;
    Branch* (*fun)();
};

// clang-format off
static Array<Rule> const rules = {
    {"module", module},
    {"mod", mod},
    // patterns
    {"pattern", pattern},
    {"match_value", match_value},
    {"match_singleton", match_singleton},
    {"match_sequence", match_sequence},
    {"match_mapping", match_mapping},
    {"match_class", match_class},
    {"match_star", match_star},
    {"match_as", match_as},
    {"match_or", match_or},
    // statements
    {"statement", statement},
    {"functiondef", functiondef},
    {"classdef", classdef},
    {"return_", return_},
    {"del", del},
    {"assign", assign},
    {"typealias", typealias},
    {"aug_assign", aug_assign},
    {"ann_assign", ann_assign},
    {"for_", for_},
    {"while_", while_},
    {"if_", if_},
    {"with", with},
    {"match", match},
    {"raise", raise},
    {"try_", try_},
    {"try_star", try_star},
    {"assert_", assert_},
    {"import", import},
    {"import_from", import_from},
    {"global", global},
    {"nonlocal", nonlocal},
    {"expression", expression},
    {"pass", pass},
    {"break_", break_},
    {"continue_", continue_},
    // expressions
    {"expr", expr},
    {"bool_", bool_},
    {"namedexpr", namedexpr},
    {"binary", binary},
    {"unary", unary},
    {"compare", compare},
    {"lambda", lambda},
    {"ifexp", ifexp},
    {"await", await},
    {"yield", yield},
    {"yield_from", yield_from},
    {"call", call},
    {"formatted_value", formatted_value},
    {"joined_str", joined_str},
    {"constant", constant},
    {"attribute", attribute},
    {"subscript", subscript},
    {"starred", starred},
    {"name", name},
    {"list", list},
    {"slice", slice},
    {"tuple", tuple},
    {"dict", dict},
    {"set", set},
    {"listcomp", listcomp},
    {"setcomp", setcomp},
    {"dictcomp", dictcomp},
    {"generatorexp", generatorexp},
    // lython extension
    {"xml", xml},
};
// clang-format on

static Rule const* find_rule(Str const& name) {
    for (Rule const& r: rules) {
        if (name == r.name) {
            return &r;
        }
    }
    return nullptr;
}

static Array<int> parse_path(const char* str) {
    Array<int>        path;
    std::stringstream ss(str);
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
              << " [rule...] [-n count] [-s seed] [-d depth] [-b budget] [-o dir] [-r path] [-p] [-l]\n";
}

int main(int argc, const char* argv[]) {
    Array<Rule const*> selected;

    int        count      = 1;
    unsigned   seed       = std::random_device()();
    int        max_depth  = 10;
    int        budget     = 250;
    Str        output_dir = "";
    bool       print_path = false;
    bool       replay     = false;
    Array<int> replay_path;

    for (int i = 1; i < argc; i++) {
        Str  arg       = argv[i];
        bool has_value = i + 1 < argc;

        if (arg == "-h" || arg == "--help") {
            usage(argv[0]);
            return 0;
        } else if (arg == "-l") {
            for (Rule const& r: rules) {
                std::cout << r.name << "\n";
            }
            return 0;
        } else if (arg == "-p") {
            print_path = true;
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
            replay      = true;
            replay_path = parse_path(argv[++i]);
        } else if (Rule const* r = find_rule(arg)) {
            selected.push_back(r);
        } else {
            std::cerr << "Unknown rule or option: " << arg << "\n";
            usage(argv[0]);
            return 1;
        }
    }

    if (selected.empty()) {
        for (Rule const& r: rules) {
            selected.push_back(&r);
        }
    }

    for (Rule const* rule: selected) {
        Branch* root = rule->fun();

        for (int i = 0; i < count; i++) {
            unsigned  sample_seed = seed + unsigned(i);
            Generator gen(sample_seed, max_depth, budget);
            if (replay) {
                gen.set_replay(replay_path);
            }

            Str code = generate(root, gen);
            if (code.empty() || code.back() != '\n') {
                code += "\n";
            }

            std::stringstream header;
            header << "# rule: " << rule->name << " seed: " << sample_seed << "\n";
            if (print_path) {
                header << "# path: ";
                for (size_t k = 0; k < gen.path.size(); k++) {
                    header << (k ? "," : "") << gen.path[k];
                }
                header << "\n";
            }

            if (output_dir.empty()) {
                std::cout << header.str() << code << "\n";
            } else {
                Str           path = output_dir + "/" + rule->name + "_" + std::to_string(i) + ".py";
                std::ofstream out(path);
                if (!out) {
                    std::cerr << "Could not open " << path << "\n";
                    return 1;
                }
                out << header.str() << code;
            }
        }
    }

    return 0;
}
