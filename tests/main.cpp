#define CATCH_CONFIG_RUNNER
#include <catch2/catch_all.hpp>

#include "utilities/metadata.h"
#include "utilities/names.h"

#include "lexer/lexer.h"
#include "lexer/token.h"
#include "utilities/strings.h"

#include <cstdlib>
#include <string>
#include <vector>

// the options of a test binary that Catch2 does not know: Catch2 would take them as test names
// or as a case spec. tests/fuzz_test.cpp takes `--seed-base <n>` and `--count <n>` (the sweep
// of `make fuzz-long` walks 2000 seeds instead of the seeded CI set, docs/fuzzing.rst); the
// other test binaries take none, and are unaffected.
//
// The hook is called once, before Catch2 sees any argument, with the whole command line; it
// returns the arguments Catch2 must be given. The array handed over is a copy of the process
// one, so a hook never writes to the memory of the process.
//
// The hook is a weak *function*: a test binary that takes options of its own defines it and is
// called through it, and one that takes none (every binary but tests/fuzz_test.cpp) is given
// its arguments as they are. A weak *variable* would not do: tests/main.cpp is linked into
// every test binary, and a defined-but-undefined weak data symbol reads as null only when the
// whole program is linked at once -- with a static library (the Catch2 of this build) it reads
// as garbage and the binary segfaults before main. See docs/fuzzing.rst, "The seeds, the
// ctests and the long sweep"
extern "C" std::vector<char*> lython_catch_arguments(int, char**) __attribute__((weak));

static std::vector<char*> catch_arguments(int argc, char* argv[]) {
    if (lython_catch_arguments != nullptr) {
        return lython_catch_arguments(argc, argv);
    }
    return std::vector<char*>(argv, argv + argc);
}

int main(int argc, char* argv[]) {
    using namespace lython;

    // the options the test binaries took are read off the command line and gone from what
    // Catch2 is given
    std::vector<char*> args = catch_arguments(argc, argv);

    // set_log_level(LogLevel::Trace, true);
    // set_log_level(LogLevel::Debug, true);
    // set_log_level(LogLevel::Info, true);
    // set_log_level(LogLevel::Warn, true);
    // set_log_level(LogLevel::Error, true);
    // set_log_level(LogLevel::Fatal, true);

    // the traces of the parser and of sema (one line per visited node), the debug and info
    // logs are hundreds of MB per test binary: a large part of the time of the tests in a -O0
    // build. LY_TEST_LOG=1 shows them
    char const* show_logs = std::getenv("LY_TEST_LOG");
    if (show_logs == nullptr || std::string(show_logs) != "1") {
        outlog().disable(LogLevel::Trace);
        outlog().disable(LogLevel::Debug);
        outlog().disable(LogLevel::Info);
    }

    bool show = false;

    register_globals();
    show_alloc_stats_on_destroy(show);
    show_string_stats_on_destroy(show);

    int result = Catch::Session().run(int(args.size()), args.data());

    return result;
}
