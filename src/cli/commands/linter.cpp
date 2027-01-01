#include "cli/commands/linter.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "ast_json.h"
#include "diagnostics_json.h"
#include "json/json.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include "utilities/strings.h"

#include <algorithm>

namespace lython {

argparse::ArgumentParser* LinterCmd::parser() {
    argparse::ArgumentParser* p = new_parser();

    p->add_argument("file")  //
        .help("file to analyse");

    p->add_argument("--ast")  //
        .help("print the module after semantic analysis")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--bindings")  //
        .help("print the bindings (names, deduced types, values) after semantic analysis")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--path")  //
        .help("additional import path")
        .default_value(std::string(""));

    p->add_argument("-q", "--quiet")  //
        .help("only print the errors, without location context")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--verbose")  //
        .help("show the compiler logs (the imports sema reads, the modules of lib/) on stdout")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--no-logs")  //
        .help("never show the compiler logs (the default of `lython rvm`)")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--json")  //
        .help("print the diagnostics as a JSON document (code, severity, message, range)")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--ast-json")  //
        .help("print the AST of the file as a JSON document (one object per node: its stable id, "
              "its kind, its range, the type sema gave it, its fields) and nothing else")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--ast-json-pretty")  //
        .help("the same, indented (implies --ast-json)")
        .default_value(false)
        .implicit_value(true);

    p->add_argument("--strict")  //
        .help("fail on the warnings too (an error already fails)")
        .default_value(false)
        .implicit_value(true);

    return p;
}

int LinterCmd::main(argparse::ArgumentParser const& args) {
    // The logs of the compiler (the tokens the parser traces, the imports sema reads, the modules
    // of lib/ it analyses) go to stdout, where `lython lint` prints its diagnostics. They are off
    // by default: a lint reads the modules of the standard library, and their logs are far more
    // than the diagnostics (--no-logs, or the absence of --verbose: `lython rvm` does the same).
    // --verbose puts them back on stdout, mixed with the diagnostics
    bool verbose = args.get<bool>("--verbose");
    if (!verbose || args.get<bool>("--no-logs")) {
        outlog().disable_all();
    }

    // --ast-json writes the document and nothing else on stdout, so the diagnostics of --json have
    // nowhere to go: the two flags together are a mistake, and the run fails rather than answering
    // with one of them and not the other
    bool ast_json = args.get<bool>("--ast-json") || args.get<bool>("--ast-json-pretty");
    if (ast_json && args.get<bool>("--json")) {
        std::cerr << "lython lint: --ast-json and --json are mutually exclusive: --ast-json writes"
                  << " the AST and nothing else, --json the diagnostics\n";
        return 2;
    }

    std::string file = args.get<std::string>("file");

    FileBuffer reader(String(file.c_str()));
    Lexer      lex(reader);
    Parser     parser(lex);

    Module* mod = parser.parse_module();

    bool quiet  = args.get<bool>("--quiet");
    bool json   = args.get<bool>("--json");
    bool strict = args.get<bool>("--strict");

    // the diagnostics of the parser and of sema are one list of records
    Array<Diagnostic> diagnostics = parser.diagnostics();

    // --ast-json: the document of the module is the whole output, so a file that did not parse has
    // no document: the error of the parser goes to stderr and the run fails (sema assumes a
    // syntactically correct AST, it never runs on a half built module)
    if (ast_json && parser.has_errors()) {
        parser.show_diagnostics(std::cerr);
        delete mod;
        return 1;
    }

    std::string path = args.get<std::string>("--path");

    // The imports of this analysis are its own: `lython lint` runs one analysis and ends, the hooks
    // another embedding set on the process wide cache (the wasm API, the tests) are not its
    // business, and the modules it reads are not kept for a later analysis of the process
    ImportLib imports;
    // --path: the directory the modules of the program are looked up in
    if (!path.empty()) {
        imports.add_to_path(String(path.c_str()));
    }
    // the modules of the register VM: the ones it has the source of are analysed by sema, the
    // native modules (C++ code) are bound with unknown content
    imports.runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    imports.read_source = [](String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = String(code.c_str());
            source.file = String(file.c_str());
        }
        return source;
    };

    SemanticAnalyser sema(&imports);
    sema.exec(mod, 0);
    for (Diagnostic const& diagnostic: sema.diagnostics(&lex)) {
        diagnostics.push_back(diagnostic);
    }

    // an error fails the lint, a warning only with --strict (nothing emits one yet)
    std::size_t blocking = count_blocking(diagnostics);
    bool warned = std::any_of(diagnostics.begin(), diagnostics.end(), [](Diagnostic const& d) {
        return d.severity == Severity::Warning;
    });
    bool failed = blocking > 0 || (strict && warned);

    if (ast_json) {
        json::Format format = json::Format();
        if (args.get<bool>("--ast-json-pretty")) {
            format = json::Format::indented("    ");
        }
        std::cout << ast_to_json(mod, format) << "\n";
    } else if (json) {
        std::cout << diagnostics_to_json(diagnostics, json::Format::indented("    ")) << "\n";
    } else if (!diagnostics.empty()) {
        if (quiet) {
            // the messages of the diagnostics, the parsing errors in full (--quiet shortens the
            // ones of sema: they have a location of their own)
            std::size_t parsed = parser.get_errors().size();
            if (parsed > 0) {
                parser.show_diagnostics(std::cout);
            }
            for (std::size_t i = parsed; i < diagnostics.size(); i++) {
                std::cout << diagnostics[i].message << "\n";
            }
        } else {
            // the parsing errors first, with the printer of the parser (it has the tokens of the
            // line and the location of the compiler), then the records of sema
            std::size_t parsed = parser.get_errors().size();
            if (parsed > 0) {
                parser.show_diagnostics(std::cout);
            }
            for (std::size_t i = parsed; i < diagnostics.size(); i++) {
                std::cout << "  ";
                SemaErrorPrinter(std::cout, &lex).print(diagnostics[i]);
                std::cout << "\n";
            }
        }
    }

    if (args.get<bool>("--ast") && !ast_json) {
        std::cout << str(mod) << "\n";
    }

    if (args.get<bool>("--bindings")) {
        sema.bindings.dump(std::cout);
    }

    delete mod;
    return failed ? 1 : 0;
}

}  // namespace lython
