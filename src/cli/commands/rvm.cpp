#include "cli/commands/rvm.h"

#include "cli/coverage_options.h"

#include "ast/nodes.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "lowering/anf.h"
#include "parser/parser.h"
#include "rvm/capabilities.h"
#include "rvm/coverage.h"
#include "rvm/compiler.h"
#include "rvm/limits.h"
#include "rvm/vm.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace lython {

namespace {

// a comma separated list of names ('' is nothing, 'all' is the whole set); the spaces around a
// name are not part of it
std::vector<std::string> split_list(std::string const& text) {
    std::vector<std::string> items;
    if (text.empty()) {
        return items;
    }
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(',', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string item = text.substr(start, end - start);
        std::size_t first = item.find_first_not_of(" \t");
        std::size_t last  = item.find_last_not_of(" \t");
        if (first != std::string::npos) {
            items.push_back(item.substr(first, last - first + 1));
        }
        start = end + 1;
    }
    return items;
}

// 'all' in a list of names: every capability (--allow=all) or none of them (--deny=all)
bool is_all(std::vector<std::string> const& items) {
    return std::any_of(items.begin(), items.end(),
                       [](std::string const& item) { return item == "all" || item == "ALL"; });
}

// the capabilities of a list of names: 'all' is the whole set, an unknown name is an error
rvm::Capabilities parse_capabilities(std::vector<std::string> const& items) {
    rvm::Capabilities caps;
    for (std::string const& item: items) {
        caps = item == "all" || item == "ALL" ? rvm::Capabilities::all()
                                              : caps.with(rvm::parse_capability(item));
    }
    return caps;
}

// the number of a limit flag: anything but a number is an error of the command line
std::int64_t parse_number(std::string const& text, char const* flag) {
    if (text.empty()) {
        return 0;
    }
    char*  end   = nullptr;
    double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') {
        throw std::invalid_argument(std::string(flag) + " expects a number: " + text);
    }
    return static_cast<std::int64_t>(value);
}

// the same for a limit that is a number of seconds: the fraction of the second is kept
// (--time=0.2 is 0.2 seconds, not 0)
double parse_seconds(std::string const& text, char const* flag) {
    if (text.empty()) {
        return 0;
    }
    char*  end   = nullptr;
    double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') {
        throw std::invalid_argument(std::string(flag) + " expects a number: " + text);
    }
    return value;
}

}  // namespace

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
    // python's -O / -OO. `-OO` is registered on its own: argparse would otherwise read it as two
    // `-O` and throw a duplicate argument
    p->add_argument("-O")
        .help("optimize the code: the assert statements are left out and __debug__ is false "
              "(python's -O)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("-OO")
        .help("optimize the code like -O (python's -OO; the docstrings are kept for now)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--strict")
        .help("the sema diagnostics are errors: the program does not run when sema reports one")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--stats").help("print execution statistics").default_value(false).implicit_value(true);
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

    // the sandbox (rvm/limits.h): what the program may do, and how far it may go. The limits are
    // read as text: a default of a different type than the one the caller asks for is a
    // std::bad_any_cast, so the numbers are parsed here and 0 means "no limit"
    p->add_argument("--sandbox")
        .help("run the program in a sandbox: no capability, the modules that touch the OS refused "
              "(_os, threads; _os is kept when --root scopes the disk)")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--allow")
        .help("comma separated list of the capabilities granted (FileRead,Output,Clock,Random,"
              "EventLoop,Environment,Exit,Threads,FileWrite,Input,Network), or 'all'; implies "
              "--sandbox")
        .default_value(std::string(""));
    p->add_argument("--deny")
        .help("comma separated list of the capabilities refused ('all' refuses every one); implies "
              "--sandbox")
        .default_value(std::string(""));
    p->add_argument("--root")
        .help("the directory FileRead / FileWrite are scoped to: every path of the program is "
              "resolved against it (the root itself is canonicalized) and a path that leaves it, "
              "through a '..' or a symbolic link, is a PermissionError (implies --sandbox)")
        .default_value(std::string(""));
    p->add_argument("--steps")
        .help("the safe points (calls, backward jumps) the program may take (0: no limit)")
        .default_value(std::string("0"));
    p->add_argument("--memory")
        .help("the bytes of the VM heap the program may use (0: no limit)")
        .default_value(std::string("0"));
    p->add_argument("--time")
        .help("the wall time of the run in seconds (0: no limit)")
        .default_value(std::string("0"));
    p->add_argument("--max-output")
        .help("the bytes the program may write to its output (0: no limit)")
        .default_value(std::string("0"));
    p->add_argument("--max-depth")
        .help("the recursion depth the program may reach (0: the default of the VM)")
        .default_value(std::string("0"));
    p->add_argument("--stop-reason")
        .help("print 'stopped: <reason>' on stderr when the run did not finish")
        .default_value(false)
        .implicit_value(true);

    // the coverage (rvm/coverage.h). `--coverage=lcov` and the globs are read off argv before
    // argparse (coverage_options above); the two options below are the spellings argparse can
    // parse, so `lython rvm --file x.py --coverage-report lcov` works too
    p->add_argument("--coverage")
        .help("measure the line and branch coverage of the run and print the report on stdout, "
              "after the output of the program")
        .default_value(false)
        .implicit_value(true);
    p->add_argument("--coverage-report")
        .help("the format of the report: text (default), lcov, json or annotate")
        .default_value(std::string(""));
    p->add_argument("--cov-include")
        .help("a glob of the files the report shows (repeatable; the standard library and the "
              "pseudo files are left out unless one of them names a file)")
        .default_value(std::vector<std::string>{})
        .append();
    p->add_argument("--cov-omit")
        .help("a glob of the files the report leaves out (repeatable)")
        .default_value(std::vector<std::string>{})
        .append();

    p->add_argument("args").help("the arguments of the program (sys.argv[1:])").remaining();
    return p;
}

int RegisterVMCmd::main(argparse::ArgumentParser const& args) {
    // the coverage (cli/coverage_options.h): the `=` spellings are read off the command line of
    // the process (cli.cpp already took them out of it for the parser), the ones argparse can
    // parse are merged into them
    CoverageOptions coverage;
    // the tokens of the coverage options argparse parsed: the command line of the process is the
    // one the parser was given (cli.cpp), so an option it parsed is an option the command was
    // given. They are collected here because `read_coverage_options` takes the `=` spellings out
    // of the command line before the parser sees them
    std::vector<std::string> given;
    try {
        // a copy: the options are erased from the copy the parser was not given, the command's own
        // argv keeps them for the next call (the tests runner runs a file per VM)
        std::vector<std::string> options_argv(argv.begin(), argv.end());
        coverage = read_coverage_options(options_argv);
        for (std::size_t at = 0; at < argv.size(); at++) {
            std::string const& token = argv[at];
            if (token == "--coverage" || token == "--coverage-report" || token == "--cov-include" ||
                token == "--cov-omit") {
                given.push_back(token);
            }
        }
        merge_coverage_args(args, coverage);
        coverage.format = coverage_format(coverage.format);
    } catch (std::invalid_argument const& error) {
        // the same shape as the message the parser gives an option it cannot parse (cli.cpp)
        std::cerr << error.what() << std::endl;
        return 1;
    }
    if (!given.empty()) {
        coverage.measure = true;
    }

    std::string file = args.get<std::string>("--file");
    if (!args.get<bool>("--verbose")) {
        outlog().disable_all();
    }

    // the sandbox (rvm/limits.h): --sandbox, --allow and --deny are the three ways to say what
    // the program may do. Without any of them the VM keeps every capability, like before the
    // sandbox flags existed (every existing ctest stays byte identical)
    bool sandbox = args.get<bool>("--sandbox") || !args.get<std::string>("--allow").empty() ||
                   !args.get<std::string>("--deny").empty() || !args.get<std::string>("--root").empty();
    rvm::SandboxOptions options;
    try {
        if (sandbox) {
            std::vector<std::string> allow = split_list(args.get<std::string>("--allow"));
            std::vector<std::string> deny  = split_list(args.get<std::string>("--deny"));
            // granted, then every refused name taken out of it: 'all' in --allow is the whole
            // set, 'all' in --deny nothing at all
            rvm::Capabilities granted = parse_capabilities(allow);
            if (is_all(deny)) {
                granted = rvm::Capabilities::none();
            } else {
                for (std::string const& name: deny) {
                    granted = granted.without(rvm::parse_capability(name));
                }
            }
            options.caps = granted;
            options.root = args.get<std::string>("--root");
            options.limits.steps      = parse_number(args.get<std::string>("--steps"), "--steps");
            options.limits.memory     = parse_number(args.get<std::string>("--memory"), "--memory");
            options.limits.seconds    = parse_seconds(args.get<std::string>("--time"), "--time");
            options.limits.output     = parse_number(args.get<std::string>("--max-output"), "--max-output");
            options.limits.max_depth  = parse_number(args.get<std::string>("--max-depth"), "--max-depth");
        }
    } catch (std::invalid_argument const& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }

    std::ifstream input(file);
    if (!input) {
        std::cerr << "cannot open " << file << "\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();
    std::string code = buffer.str();

    std::unique_ptr<rvm::VM> made = sandbox ? rvm::VM::sandbox(options) : std::make_unique<rvm::VM>();
    rvm::VM&                 vm   = *made;
    vm.fold_constants = !args.get<bool>("--no-fold");
    // -O / -OO: the asserts are stripped and __debug__ is false (VM::set_optimize)
    if (args.get<bool>("-O") || args.get<bool>("-OO")) {
        vm.set_optimize(args.get<bool>("-OO") ? 2 : 1);
    }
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
    // the coverage (rvm/coverage.h): the VM measures the run when the coverage is set before its
    // first run_source; the report is printed once the program is over
    if (coverage.measure) {
        vm.coverage = std::make_shared<rvm::Coverage>();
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
            // the same level the run compiles at: the lowered code shows the asserts gone
            anf.optimize = vm.optimize;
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

    rvm::RunResult result = vm.run_source(code, file);
    std::cout.flush();

    if (args.get<bool>("--stats")) {
        std::cerr << "instructions: " << vm.stats.instructions << "\n"
                  << "collections:  " << vm.stats.collections << "\n"
                  << "freed:        " << vm.stats.freed << "\n"
                  << "objects:      " << vm.object_count() << "\n"
                  << "folded:       " << vm.stats.folded << " (" << vm.stats.fold_evaluations << " evaluations, "
                  << vm.stats.fold_vms << " vms, " << vm.stats.fold_seconds * 1000 << " ms)\n";
        // why the run stopped (rvm/limits.h)
        std::cerr << "stopped:      " << rvm::stop_reason_name(result.reason) << "\n";
    }

    // --stop-reason: one line on stderr, only when the run did not finish
    if (args.get<bool>("--stop-reason") && result.reason != rvm::StopReason::Finished) {
        std::cerr << "stopped: " << rvm::stop_reason_name(result.reason) << "\n";
    }

    if (!result.ok) {
        std::cerr << result.error;
        std::cerr.flush();
    }
    // the coverage report (rvm/coverage.h): on stdout, after the output of the program and before
    // the shutdown, so the report of a run that raised is printed too
    if (vm.coverage != nullptr) {
        vm.snapshot_coverage(file, result.protos);
        rvm::coverage_report(coverage.format, *vm.coverage, vm, std::cout, coverage.include, coverage.omit);
        std::cout.flush();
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
