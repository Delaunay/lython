#include "cli/commands/linter.h"

#include "ast/nodes.h"
#include "ast/ops.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "sema/sema.h"
#include "utilities/strings.h"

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

    return p;
}

int LinterCmd::main(argparse::ArgumentParser const& args) {
    std::string file = args.get<std::string>("file");

    FileBuffer reader(String(file.c_str()));
    Lexer      lex(reader);
    Parser     parser(lex);

    Module* mod = parser.parse_module();

    bool quiet = args.get<bool>("--quiet");
    bool failed = parser.has_errors();

    if (failed) {
        parser.show_diagnostics(std::cout);
    }

    std::string path = args.get<std::string>("--path");
    if (!path.empty()) {
        ImportLib::instance()->add_to_path(String(path.c_str()));
    }

    // the modules of the register VM: the ones it has the source of are analysed by sema, the
    // native modules (C++ code) are bound with unknown content
    ImportLib::instance()->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    ImportLib::instance()->read_source = [](String const& name) {
        ImportLib::ModuleSource source;
        std::string             code;
        std::string             file;
        if (rvm::module_source(std::string(name.c_str()), code, file)) {
            source.code = String(code.c_str());
            source.file = String(file.c_str());
        }
        return source;
    };

    SemanticAnalyser sema;
    sema.exec(mod, 0);

    if (sema.has_errors()) {
        failed = true;
        if (quiet) {
            for (auto& err: sema.errors) {
                std::cout << err->what() << "\n";
            }
        } else {
            sema.show_diagnostic(std::cout, &lex);
        }
    }

    if (args.get<bool>("--ast")) {
        std::cout << str(mod) << "\n";
    }

    if (args.get<bool>("--bindings")) {
        sema.bindings.dump(std::cout);
    }

    delete mod;
    return failed ? 1 : 0;
}

}  // namespace lython
