//
// The fuzzer harness (see fuzz_harness.h): generate, analyse, run, save
//
#include "fuzz_harness.h"

// the grammar of the fuzzer first: it declares its own `Array` / `String` aliases and its own
// `Keyword`, `Identifier`, `String`, `Optional`, `Pair` nodes, which clash with the ones of
// the AST (`ast/nodes.h`, `dtypes.h`) the diagnostics of the harness come from
#include "libtest_fuzzer.h"

#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "rvm/vm.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/recursion.h"

#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <filesystem>
#include <sstream>

// the CPython oracle (python_output) reads the interpreter through a pipe: MSVC names those
// functions with a leading underscore (windows.yml builds the tests)
#if defined(_WIN32)
#define lython_popen _popen
#define lython_pclose _pclose
#else
#define lython_popen popen
#define lython_pclose pclose
#endif

namespace lython {
namespace fuzz {

namespace {

// the grammar is named one by one (`using namespace lython::grammar` would make its `String`,
// `Array`, `Str` aliases ambiguous with the lython ones used all over this file)
namespace g = ::lython::grammar;
using g::Branch;
using g::Generator;
using g::Str;

// the rules of the grammar, unqualified in the table below
using g::module;
using g::mod;
using g::pattern;
using g::match_value;
using g::match_singleton;
using g::match_sequence;
using g::match_mapping;
using g::match_class;
using g::match_star;
using g::match_as;
using g::match_or;
using g::statement;
using g::functiondef;
using g::classdef;
using g::return_;
using g::del;
using g::assign;
using g::typealias;
using g::aug_assign;
using g::ann_assign;
using g::for_;
using g::while_;
using g::if_;
using g::with;
using g::match;
using g::raise;
using g::try_;
using g::try_star;
using g::assert_;
using g::import;
using g::import_from;
using g::global;
using g::nonlocal;
using g::expression;
using g::pass;
using g::break_;
using g::continue_;
using g::expr;
using g::bool_;
using g::namedexpr;
using g::binary;
using g::unary;
using g::compare;
using g::lambda;
using g::ifexp;
using g::await;
using g::yield;
using g::yield_from;
using g::call;
using g::formatted_value;
using g::joined_str;
using g::constant;
using g::attribute;
using g::subscript;
using g::starred;
using g::name;
using g::list;
using g::slice;
using g::tuple;
using g::dict;
using g::set;
using g::listcomp;
using g::setcomp;
using g::dictcomp;
using g::generatorexp;
using g::xml;
using g::typed_program;
using g::typed_statement;
using g::typed_expr;
using g::typed_atom;

// the grammar rules of the fuzzer, the names the `fuzzer` command line takes
struct Rule {
    char const* name;
    g::Branch* (*fun)();
};

// clang-format off
Rule const rules_table[] = {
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
    // typed mode: programs that parse, pass sema --strict and run
    {"typed_program", typed_program},
    {"typed_statement", typed_statement},
    {"typed_expr", typed_expr},
    {"typed_atom", typed_atom},
};
// clang-format on

Rule const* find_rule(String const& name) {
    for (Rule const& r: rules_table) {
        if (name == r.name) {
            return &r;
        }
    }
    return nullptr;
}

// the rule of that name, nullptr when the name is unknown
static Branch* rule_of(String const& name) {
    Rule const* r = find_rule(name);
    return r == nullptr ? nullptr : r->fun();
}

}  // namespace

std::vector<String> const& rules() {
    static std::vector<String> names = [] {
        std::vector<String> out;
        for (Rule const& r: rules_table) {
            out.push_back(String(r.name));
        }
        return out;
    }();
    return names;
}

String path_to_string(std::vector<int> const& path) {
    std::stringstream ss;
    for (size_t i = 0; i < path.size(); i++) {
        ss << (i ? "," : "") << path[i];
    }
    return String(ss.str());
}

Program generate_program(String const& rule, unsigned seed, int max_depth, int budget) {
    Branch* root = rule_of(rule);
    if (root == nullptr) {
        return Program{String(""), std::vector<int>(), std::string(rule.data(), rule.size()), seed};
    }

    g::Generator gen(seed, max_depth, budget);
    Str          code = g::generate(root, gen);
    if (code.empty() || code.back() != '\n') {
        code += "\n";
    }
    Program program;
    program.code      = String(code);
    program.path      = std::vector<int>(gen.path.begin(), gen.path.end());
    program.rule      = std::string(rule.data(), rule.size());
    program.seed      = seed;
    program.max_depth = max_depth;
    program.budget    = budget;
    return program;
}

Program replay_program(String const& rule, std::vector<int> const& path, int max_depth, int budget) {
    Branch* root = rule_of(rule);
    if (root == nullptr) {
        return Program{String(""), path, std::string(rule.data(), rule.size()), 0};
    }

    // the same limits the program was generated with: `Builder::choose` / `count` ask
    // `gen.exhausted()`, so a path replayed with the wrong depth or budget takes other
    // choices and gives another program back
    g::Generator gen(0, max_depth, budget);
    gen.set_replay(path);
    Str          code = g::generate(root, gen);
    if (code.empty() || code.back() != '\n') {
        code += "\n";
    }
    Program program;
    program.code      = String(code);
    program.path      = path;
    program.rule      = std::string(rule.data(), rule.size());
    program.max_depth = max_depth;
    program.budget    = budget;
    return program;
}

namespace {

// the body of `analyse`: the lexer, the parser and sema of `code`, the records copied into
// `outcome` (the parser's first, then sema's). The module is owned by this function and freed
// after its diagnostics were read and their `anchor` nulled: a `Diagnostic` copy never
// outlives the module
void analyse_into(Outcome& outcome, String const& code) {
    Str          reader_code = std::string(code.data(), code.size());
    StringBuffer reader(reader_code, String("fuzz.py"));
    Lexer      lex(reader);
    Parser     parser(lex);
    Module*    mod = parser.parse_module();

    outcome.parsed = !parser.has_errors();
    // the records of the parser, the module is not analysed on top of them (the parser made
    // the tree it could of the invalid source)
    for (Diagnostic const& diagnostic: parser.diagnostics()) {
        outcome.diagnostics.push_back(diagnostic);
    }

    if (outcome.parsed && mod != nullptr) {
        // a module the fuzzer generates is not a file on the disk: the imports are the ones
        // the register VM provides, nothing is read (the same setup as `rvm::analyse_code`)
        ImportLib imports;
        imports.read_files     = false;
        imports.runtime_module = [](String const&) { return true; };

        // what sema makes of the shared builtin types belongs to the module being analysed
        GCObject* previous_owner = GCObject::shared_owner();
        GCObject::shared_owner() = mod;
        struct Restore {
            GCObject* owner;
            ~Restore() { GCObject::shared_owner() = owner; }
        } restore{previous_owner};

        SemanticAnalyser sema(&imports);
        sema.rewrite_calls = false;
        try {
            sema.exec(mod, 0);
        } catch (RecursionDepthError const&) {
            // a program nested deeper than the stack: the same error the compiler reports
            Diagnostic too_deep;
            too_deep.code    = String("E-recursion");
            too_deep.message = String("RecursionError: maximum recursion depth exceeded during compilation");
            too_deep.file    = String("fuzz.py");
            outcome.diagnostics.push_back(too_deep);
        }

        // the records of sema: copy them before the module goes away, their `anchor` points
        // into it (the messages are String values, they survive)
        for (Diagnostic const& diagnostic: sema.diagnostics(&lex)) {
            outcome.diagnostics.push_back(diagnostic);
        }
    }

    // the module owns the anchors of the records: free it after they were read (the `String`
    // fields of the records are copies)
    delete mod;

    // ... and the anchors go away with it: a copy of a record outlives the module, its
    // `anchor` would dangle
    for (Diagnostic& diagnostic: outcome.diagnostics) {
        diagnostic.anchor = nullptr;
    }

    if (!outcome.diagnostics.empty()) {
        Diagnostic const& first = outcome.diagnostics.front();
        outcome.code            = first.code;
        outcome.lineno          = first.range.lineno;
        outcome.message         = first.message;
    }
}

}  // namespace

Outcome analyse(Program const& program) {
    Outcome outcome;

    // the parser and sema log what they do (`[T] ...`): with hundreds of generated programs
    // that is what fills a terminal, and the harness only reports the diagnostics
    outlog().disable_all();

    analyse_into(outcome, program.code);
    return outcome;
}

Outcome analyse_text(String const& code) {
    Outcome outcome;
    outlog().disable_all();
    analyse_into(outcome, code);
    return outcome;
}

Outcome run(Program const& program) {
    Outcome outcome;

    // the logs of the VM would mix with the output of the program
    outlog().disable_all();

    std::stringstream out;
    std::stringstream err;
    rvm::VM           vm;
    vm.out = &out;
    vm.err = &err;

    rvm::RunResult r = vm.run_source(std::string(program.code.data(), program.code.size()), "<fuzz>");
    vm.shutdown();  // atexit, the finalizers left

    outcome.ran    = r.ok;
    outcome.output = String(out.str());
    outcome.error  = String(err.str() + r.error);
    return outcome;
}

#if defined(_WIN32)
namespace {
char const* python_binary = "python";
}  // namespace
#else
namespace {
char const* python_binary = "python3";
}  // namespace
#endif

String python_output(Program const& program) {
    // the program is written to a temp file of its own (the name carries the rule and the seed:
    // two runs of the tests do not collide), run with CPython and its output read back
    std::filesystem::path dir = std::filesystem::temp_directory_path();
    std::string           name = "lython_fuzz_" + program.rule + "_" + std::to_string(program.seed) + ".py";
    std::filesystem::path file = dir / name;

    {
        std::ofstream out(file);
        if (!out) {
            return String("");
        }
        out << std::string(program.code.data(), program.code.size());
    }

    std::string command = std::string(python_binary) + " " + file.string() + " 2>&1";
    FILE*       pipe    = lython_popen(command.c_str(), "r");
    if (pipe == nullptr) {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        return String("");
    }

    std::string output;
    char        buffer[4096];
    size_t      got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
        output.append(buffer, got);
    }
    int status = lython_pclose(pipe);

    std::error_code ec;
    std::filesystem::remove(file, ec);

    // a program that raised is not a differential sample: the harness reports "" and the
    // caller sees that CPython did not print what lython printed
    if (status != 0) {
        return String("");
    }
    return String(output);
}

bool save_failure(String const& dir, String const& name, Program const& program, String const& note) {
    Str file_path = std::string(dir.data(), dir.size()) + "/" + std::string(name.data(), name.size()) + ".py";
    std::ofstream file(file_path);
    if (!file) {
        return false;
    }
    file << "# rule: " << program.rule << " seed: " << program.seed << "\n";
    file << "# depth: " << program.max_depth << " budget: " << program.budget << "\n";
    String path_line = path_to_string(program.path);
    file << "# path: " << String(path_line.data(), path_line.size()) << "\n";
    if (!note.empty()) {
        file << "# " << note << "\n";
    }
    // the program as it was generated, no blank line after it: `fuzzer -r` gives back exactly
    // the file `save_failure` wrote
    file << std::string(program.code.data(), program.code.size());
    file.close();

    Str path_path = std::string(dir.data(), dir.size()) + "/" + std::string(name.data(), name.size()) + ".path";
    std::ofstream path(path_path);
    if (!path) {
        // the program is already written: remove it rather than leave a failure that cannot
        // be replayed
        file.close();
        std::remove(file_path.c_str());
        return false;
    }
    path << path_to_string(program.path) << "\n";
    // the limits the program was generated with, so `fuzzer -r` can give it back: they are
    // not part of the path (the first line is what `fuzzer -r` reads)
    path << "# depth: " << program.max_depth << " budget: " << program.budget << "\n";
    path.close();
    return true;
}

Limits read_limits(String const& file) {
    Limits limits;
    std::ifstream in(std::string(file.data(), file.size()));
    if (!in) {
        return limits;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] != '#') {
            continue;
        }
        size_t depth = line.find("depth:");
        if (depth == std::string::npos) {
            continue;
        }
        limits.max_depth = std::atoi(line.c_str() + depth + 6);
        size_t budget = line.find("budget:");
        if (budget != std::string::npos) {
            limits.budget = std::atoi(line.c_str() + budget + 7);
        }
    }
    return limits;
}

Program read_program(String const& file) {
    Program program;
    std::ifstream in(std::string(file.data(), file.size()));
    if (!in) {
        return program;
    }
    std::string line;
    std::string all;
    bool        body = false;
    while (std::getline(in, line)) {
        if (!body) {
            // the header of `save_failure`: the rule and the seed of the program, the limits it
            // was generated with and its decision path. A file that carries none of them (a
            // checked-in case written by hand) keeps the defaults of `Program`
            if (line.rfind("# rule: ", 0) == 0) {
                std::istringstream head(line.substr(7));
                std::string        rule;
                unsigned int       seed = 0;
                head >> rule;
                if (head >> seed) {
                    program.rule = rule;
                    program.seed = seed;
                }
                continue;
            }
            if (line.rfind("# depth: ", 0) == 0) {
                std::istringstream head(line.substr(8));
                int                depth  = 10;
                int                budget = 250;
                head >> depth >> budget;
                program.max_depth = depth;
                program.budget    = budget;
                continue;
            }
            if (line.rfind("# path: ", 0) == 0) {
                std::istringstream head(line.substr(7));
                int                value = 0;
                while (head >> value) {
                    program.path.push_back(value);
                    if (head.peek() != ',') {
                        break;
                    }
                    head.get();
                }
                continue;
            }
            // a blank line or a comment that is not a header: the program starts here, and
            // every line from it on is the program (a `#` inside it is a comment of the
            // program, not of the file)
            if (!line.empty() && line[0] != '#') {
                body = true;
            } else {
                continue;
            }
        }
        all += line;
        all += "\n";
    }
    program.code = String(all);
    return program;
}

}  // namespace fuzz
}  // namespace lython
