#include "cli/commands/rvm.h"

#include "ast/nodes.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/coverage.h"
#include "rvm/vm.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace lython {

RegisterVMCmd::RegisterVMCmd(): Command("rvm") {}

argparse::ArgumentParser* RegisterVMCmd::parser() {
    argparse::ArgumentParser* p = new_parser();
    p->add_description("Execute a file with the register VM");

    p->add_argument("--file").help("file to execute").required();
    p->add_argument("--dis").help("print the bytecode").default_value(false).implicit_value(true);
    p->add_argument("--lowered").help("print the lowered code").default_value(false).implicit_value(true);
    p->add_argument("--folded")
        .help("print the code after the constant folding (before the lowering)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--no-fold")
        .help("do not fold the constant expressions at compile time")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--strict")
        .help("the sema diagnostics are errors: the program does not run when sema reports one")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--stats").help("print execution statistics").default_value(false).implicit_value(true);
    p->add_argument("--coverage")
        .help("measure the line and branch coverage of the program (and of the modules it "
              "imports, except the standard library)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--coverage-report")
        .help("the coverage report: text (default), lcov, json or annotate")
        .default_value(std::string("text"));
    p->add_argument("--cov-include")
        .help("only the files matching this glob (repeatable)")
        .nargs(1)
        .default_value(std::vector<std::string>{});
    p->add_argument("--cov-omit")
        .help("skip the files matching this glob (repeatable)")
        .nargs(1)
        .default_value(std::vector<std::string>{});
    p->add_argument("--trace").help("trace executed instructions").default_value(false).implicit_value(true);
    p->add_argument("--verbose").help("show the compiler logs").default_value(false).implicit_value(true);
    p->add_argument("--loop")
        .help("the event loop backend of asyncio: libuv or portable (default: libuv when lython "
              "is built with it, else portable); 'host' needs an embedder that sets VM::loop_host")
        .default_value(std::string(""));
    p->add_argument("--stdlib")
        .help("the directory of the standard library (default: library.h, $LYTHONHOME)")
        .default_value(std::string(""));
    p->add_argument("--no-stdlib")
        .help("run without the standard library: the VM core only")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("args").help("the arguments of the program (sys.argv[1:])").remaining();
    return p;
}

namespace {

// argparse has no option with its value after an `=`, and the ticket spells the report that way
// (`lython rvm --coverage=lcov`). The `=` forms are taken out of argv before the parser sees it:
//   --coverage[=<report>]   --coverage-report[=<report>]
//   --cov-include=<glob>    --cov-omit=<glob>     (each repeatable)
// A `--coverage` with no `=` keeps its implicit true. An unknown `--coverage=<name>` is left to
// argparse, which rejects it.
std::vector<std::string> coverage_argv(std::vector<std::string> argv) {
    std::vector<std::string> out;
    for (std::string const& arg: argv) {
        if (arg.rfind("--coverage=", 0) == 0) {
            std::string value = arg.substr(std::string("--coverage=").size());
            out.push_back("--coverage");
            if (rvm::coverage_report_kind(value) == rvm::CoverageReport::Text && value != "text") {
                continue;  // an unknown name is the text report, the default: say nothing
            }
            out.push_back("--coverage-report");
            out.push_back(value);
            continue;
        }
        if (arg.rfind("--coverage-report=", 0) == 0) {
            out.push_back("--coverage-report");
            out.push_back(arg.substr(std::string("--coverage-report=").size()));
            continue;
        }
        if (arg.rfind("--cov-include=", 0) == 0) {
            out.push_back("--cov-include");
            out.push_back(arg.substr(std::string("--cov-include=").size()));
            continue;
        }
        if (arg.rfind("--cov-omit=", 0) == 0) {
            out.push_back("--cov-omit");
            out.push_back(arg.substr(std::string("--cov-omit=").size()));
            continue;
        }
        out.push_back(arg);
    }
    return out;
}

}  // namespace

// the arguments of the command line, the `--coverage=<report>` spelling of the ticket included
int RegisterVMCmd::main(std::vector<std::string> const& argv) {
    return main(coverage_argv(argv));
}

int RegisterVMCmd::main(argparse::ArgumentParser const& args) {
    std::string file = args.get<std::string>("--file");
    if (!args.get<bool>("--verbose")) {
        outlog().disable_all();
    }

    std::ifstream input(file);
    if (!input) {
        std::cerr << "cannot open " << file << "\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();
    std::string code = buffer.str();

    rvm::VM vm;
    vm.fold_constants = !args.get<bool>("--no-fold");
    vm.strict_sema  = args.get<bool>("--strict");
    vm.trace        = args.get<bool>("--trace");
    vm.loop_backend = args.get<std::string>("--loop");
    if (args.get<bool>("--no-stdlib")) {
        vm.set_library("");
    } else if (!args.get<std::string>("--stdlib").empty()) {
        vm.set_library(args.get<std::string>("--stdlib"));
    }
    vm.argv.push_back(file);
    if (args.is_used("args")) {
        for (std::string const& arg: args.get<std::vector<std::string>>("args")) {
            vm.argv.push_back(arg);
        }
    }

    if (args.get<bool>("--lowered") || args.get<bool>("--folded")) {
        // SEMA -> FOLD (-> LOWERING): the tree compile_code compiles
        rvm::CompileOptions  options;
        rvm::SyntaxErrorInfo error;
        options.filename                    = file;
        std::unique_ptr<lython::Module> mod = rvm::analyse_code(vm, code, options, error);
        if (mod == nullptr) {
            std::cerr << error.formatted << "\n";
            return 1;
        }
        if (args.get<bool>("--folded")) {
            std::cout << str(mod.get()) << "\n";
        }
        if (args.get<bool>("--lowered")) {
            ANormalForm anf;
            try {
                Module* lowered = cast<Module>(anf.module(mod.get(), 0));
                std::cout << str(lowered) << "\n";
                delete lowered;
            } catch (RecursionDepthError const& err) {
                std::cerr << "RecursionError: " << err.what() << "\n";
            }
        }
    }

    if (args.get<bool>("--dis")) {
        std::string     error;
        rvm::Proto*     proto = rvm::compile_source(vm, code, file, error);
        if (proto == nullptr) {
            std::cerr << error << "\n";
            return 1;
        }
        vm.disassemble(proto, std::cout);
        return 0;
    }

    // the coverage (coverage.h): the VM records the lines and the branches of the program and of
    // the modules it imports (the standard library is left out of the reports by default)
    if (args.get<bool>("--coverage")) {
        vm.coverage = std::make_shared<rvm::Coverage>();
    }

    rvm::RunResult result = vm.run_source(code, file);
    std::cout.flush();

    if (vm.coverage != nullptr) {
        vm.collect_coverage(file, result.protos);
        std::vector<std::string> include = args.get<std::vector<std::string>>("--cov-include");
        std::vector<std::string> omit    = args.get<std::vector<std::string>>("--cov-omit");
        switch (rvm::coverage_report_kind(args.get<std::string>("--coverage-report"))) {
        case rvm::CoverageReport::Lcov:
            rvm::coverage_lcov(*vm.coverage, vm, std::cout, include, omit);
            break;
        case rvm::CoverageReport::Json:
            rvm::coverage_json(*vm.coverage, vm, std::cout, include, omit);
            break;
        case rvm::CoverageReport::Annotate:
            rvm::coverage_annotate(*vm.coverage, vm, std::cout, include, omit);
            break;
        case rvm::CoverageReport::Text:
            rvm::coverage_text(*vm.coverage, vm, std::cout, include, omit);
            break;
        }
        std::cout.flush();
    }

    if (args.get<bool>("--stats")) {
        std::cerr << "instructions: " << vm.stats.instructions << "\n"
                  << "collections:  " << vm.stats.collections << "\n"
                  << "freed:        " << vm.stats.freed << "\n"
                  << "objects:      " << vm.object_count() << "\n"
                  << "folded:       " << vm.stats.folded << " (" << vm.stats.fold_evaluations << " evaluations, "
                  << vm.stats.fold_vms << " vms, " << vm.stats.fold_seconds * 1000 << " ms)\n";
    }

    if (!result.ok) {
        std::cerr << result.error;
        std::cerr.flush();
    }
    // atexit and the finalizers of the objects left, after the traceback (like python)
    vm.shutdown();
    std::cout.flush();
    std::cerr.flush();
    if (!result.ok) {
        // SystemExit: its code is the exit status
        return result.exited ? result.exit_code : 1;
    }
    return 0;
}

}  // namespace lython
