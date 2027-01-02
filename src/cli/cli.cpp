
#include "revision_data.h"

#include "cli/commands/code.h"
#include "cli/commands/codegen.h"
#include "cli/commands/complexity.h"
#include "cli/commands/debug.h"
#include "cli/commands/doc.h"
#include "cli/commands/format.h"
#include "cli/commands/install.h"
#include "cli/commands/internal.h"
#include "cli/commands/linter.h"
#include "cli/commands/profile.h"
#include "cli/commands/tests.h"
#include "cli/commands/vm.h"
#include "cli/commands/rvm.h"
#include "cli/commands/repl.h"
#include "cli/commands/tooling.h"
#include "cli/coverage_options.h"
#include "cli/mode_options.h"

#include "os/terminal.h"
#include "utilities/metadata.h"
#include "utilities/names.h"
#include "utilities/strings.h"

using namespace lython;

const char* VERSION_STRING = "\n"
                             "[0] Lython Interpreter \n"
                             "[0]   Compiler: " COMPILER_ID " " COMPILER_VERSION "\n"
                             "[0]     Branch: " _BRANCH "\n"
                             "[0]    Version: " _HASH "\n"
                             "[0]       Date: " _DATE "\n\n";




#ifndef BUILD_WEBASSEMBLY
#define BUILD_WEBASSEMBLY 1
#endif

#if BUILD_WEBASSEMBLY

#else
int main(int argc, const char* argv[]) {
    lython::os::binary_stdio();  // '\n' on every system

    auto linter   = std::make_unique<LinterCmd>();
    auto install  = std::make_unique<InstallCmd>();
    auto codegen  = std::make_unique<CodegenCmd>();
    auto complexity = std::make_unique<ComplexityCmd>();
    auto fmtcmd   = std::make_unique<FormatCmd>();
    auto debug    = std::make_unique<DebugCmd>();
    auto doc      = std::make_unique<DocCmd>();
    auto profile  = std::make_unique<ProfileCmd>();
    auto tests    = std::make_unique<TestsCmd>();
    // `lython test` is the same command under a second name
    auto test     = std::make_unique<TestsCmd>("test");
    auto internal = std::make_unique<InternalCmd>();
    auto vm       = std::make_unique<VMCmd>();
    auto rvm      = std::make_unique<RegisterVMCmd>();
    auto repl       = std::make_unique<ReplCmd>();
    auto lsp        = std::make_unique<LspCmd>();
    auto mcp        = std::make_unique<McpCmd>();

    // There is a problem when putting unique ptr inside the array :/
    Array<Command*> commands = {
        linter.get(),
        install.get(),
        codegen.get(),
        complexity.get(),
        fmtcmd.get(),
        debug.get(),
        doc.get(),
        profile.get(),
        tests.get(),
        test.get(),
        internal.get(),
        vm.get(),
        rvm.get(),
        repl.get(),
        lsp.get(),
        mcp.get(),
    };

    // Main Parser
    // --------------------------------------------
    argparse::ArgumentParser lython_args("lython", "", argparse::default_arguments::help);
    lython_args.add_description("");
    lython_args.add_argument("--show-alloc-stats")
        .help("Print memory allocation statistics")
        .default_value(false)
        .implicit_value(true);

    lython_args.add_argument("--show-string-stats")
        .help("Print string database allocations")
        .default_value(false)
        .implicit_value(true);

    lython_args.add_argument("-v", "--version")
        .action([&](const auto& /*unused*/) {
            std::cout << VERSION_STRING;
            std::exit(0);
        })
        .default_value(false)
        .help("prints version information and exits")
        .implicit_value(true)
        .nargs(0);

    for (Command* cmd: commands) {
        lython_args.add_subparser(*cmd->parser());
    }

    // the coverage options of the ticket (`--coverage=lcov`, cli/coverage_options.h): argparse
    // has no option with an `=` value, so the tokens that carry one are taken out of the command
    // line before the parser sees them. The command reads them off its own argv (Command::argv),
    // which is the command line the parser was given: the same tokens, in the same order
    std::vector<std::string> parsed_argv(argv + 1, argv + argc);
    // the tokens the coverage options take, kept here: the command reads the options off its own
    // argv (Command::argv), and `--coverage=lcov` must still be on it after the parser saw the
    // command line without it
    std::vector<std::string> coverage_tokens;
    // the tokens the options of the dial take (cli/mode_options.h, docs/mode.rst): the same
    // mechanism as the coverage options above, `--mode=python` and the ones argparse has no
    // option for (`--enable-code`, `--disable-code`, `--feature`, `--python`, `--no-pyproject`)
    std::vector<std::string> mode_tokens;
    for (std::size_t at = 0; at < parsed_argv.size(); at++) {
        std::string const& token = parsed_argv[at];
        if (token == "--coverage" || token == "--coverage-report" || token == "--cov-include" ||
            token == "--cov-omit") {
            coverage_tokens.push_back(token);
            if (at + 1 < parsed_argv.size()) {
                coverage_tokens.push_back(parsed_argv[at + 1]);
                at += 1;
            }
            continue;
        }
        if (token == "--mode" || token == "--enable-code" || token == "--disable-code" ||
            token == "--feature" || token == "--python") {
            mode_tokens.push_back(token);
            if (at + 1 < parsed_argv.size()) {
                mode_tokens.push_back(parsed_argv[at + 1]);
                at += 1;
            }
            continue;
        }
        if (token == "--no-pyproject") {
            mode_tokens.push_back(token);
            continue;
        }
        std::size_t const equal = token.find('=');
        if (equal != std::string::npos && token.compare(0, equal, "--coverage") == 0) {
            coverage_tokens.push_back(token);
            continue;
        }
        if (equal != std::string::npos && (token.compare(0, equal, "--mode") == 0 ||
                                           token.compare(0, equal, "--enable-code") == 0 ||
                                           token.compare(0, equal, "--disable-code") == 0 ||
                                           token.compare(0, equal, "--feature") == 0 ||
                                           token.compare(0, equal, "--python") == 0)) {
            mode_tokens.push_back(token);
        }
    }
    std::vector<const char*> parsed;
    // the command line the parser is given, in the shape parse_args takes. `--mode bogus` is
    // thrown as std::invalid_argument, which is not a std::runtime_error: the catch below would
    // not see it and the process would abort instead of reporting a usage error
    std::vector<std::string> parsed_text;
    try {
        // the dial options first: the tokens of a repeatable one (`--enable-code`) are taken out
        // of `parsed_argv` before `read_coverage_options` walks it, so a coverage option that
        // follows one is not read as its value
        read_mode_options(parsed_argv);
        read_coverage_options(parsed_argv);
        parsed_text.push_back(argv[0]);
        for (std::string const& token: parsed_argv) {
            parsed_text.push_back(token);
        }
        for (std::string const& token: parsed_text) {
            parsed.push_back(token.c_str());
        }
        lython_args.parse_args(int(parsed.size()), parsed.data());
    } catch (const std::exception& err) {
        std::cerr << err.what() << std::endl;
        std::cerr << lython_args;
        // the shape cli.cpp gives an option it cannot parse: exit status 2, not 255
        return 2;
    }

    // -----------------
    register_globals();
    show_alloc_stats_on_destroy(lython_args.get<bool>("--show-alloc-stats"));
    show_string_stats_on_destroy(lython_args.get<bool>("--show-string-stats"));

    // Execute command
    for (Command* cmd: commands) {
        if (lython_args.is_subcommand_used(cmd->name)) {
            // the command line of the process the parser was given, for the options argparse has
            // none of (cli/commands/rvm.cpp reads `--coverage=lcov` off it): the `=` spellings
            // were taken out above, the command reads them off a copy of this argv
            cmd->argv.assign(parsed.begin() + 1, parsed.end());
            // the coverage tokens back on the command line of the command (cli.cpp gave the
            // parser the command line without them): the command reads the options off it
            for (std::string const& token: coverage_tokens) {
                cmd->argv.push_back(token);
            }
            // the same for the options of the dial (cli/mode_options.h, docs/mode.rst)
            for (std::string const& token: mode_tokens) {
                cmd->argv.push_back(token);
            }
            return cmd->exec();
        }
    }

    // At least one command should have been selected
    std::cerr << lython_args;
    return -1;
}
#endif