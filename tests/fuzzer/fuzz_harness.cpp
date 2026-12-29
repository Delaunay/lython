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

#include <fstream>
#include <sstream>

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
    return Program{String(code), std::vector<int>(gen.path.begin(), gen.path.end()),
                   std::string(rule.data(), rule.size()), seed};
}

Program replay_program(String const& rule, std::vector<int> const& path) {
    Branch* root = rule_of(rule);
    if (root == nullptr) {
        return Program{String(""), path, std::string(rule.data(), rule.size()), 0};
    }

    g::Generator gen(0, 10, 250);
    gen.set_replay(path);
    Str          code = g::generate(root, gen);
    if (code.empty() || code.back() != '\n') {
        code += "\n";
    }
    return Program{String(code), path, std::string(rule.data(), rule.size()), 0};
}

Outcome analyse(Program const& program) {
    Outcome outcome;

    Str          reader_code = std::string(program.code.data(), program.code.size());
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
        for (auto const& error: sema.errors) {
            // the message of the errors that are not diagnostics (`RecursionError` of a
            // module too deep for sema): what the compiler of the VM reports
            if (error->cached_message.empty()) {
                error->generate_message();
            }
        }
    }

    // the module owns the anchors of the records: free it after they were read (the `String`
    // fields of the records are copies)
    delete mod;

    if (!outcome.diagnostics.empty()) {
        Diagnostic const& first = outcome.diagnostics.front();
        outcome.code            = first.code;
        outcome.lineno          = first.range.lineno;
        outcome.message         = first.message;
    }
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

bool save_failure(String const& dir, String const& name, Program const& program, String const& note) {
    Str file_path = std::string(dir.data(), dir.size()) + "/" + std::string(name.data(), name.size()) + ".py";
    std::ofstream file(file_path);
    if (!file) {
        return false;
    }
    file << "# rule: " << program.rule << " seed: " << program.seed << "\n";
    file << "# path: " << path_to_string(program.path) << "\n";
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
    path.close();
    return true;
}

}  // namespace fuzz
}  // namespace lython