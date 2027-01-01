#define CATCH_CONFIG_RUNNER
#include <catch2/catch_all.hpp>

// the main of fuzz_test only (tests/CMakeLists.txt: `ADD_EXECUTABLE(fuzz_test fuzz_main.cpp
// fuzz_test.cpp ...)`). Every other test binary is linked with tests/main.cpp, which is left
// exactly as it is: the two sweep options of the fuzzer (`--seed-base <n>`, `--count <n>`,
// docs/fuzzing.rst "The seeds, the ctests and the long sweep") are read here, before Catch2 sees
// any argument -- Catch2 would take them as test names or as a case spec -- and the options are
// then gone from the command line it is given.
//
// This file is the setup of tests/main.cpp with the option reading added. It is a main of its own
// and not a hook in the shared one: a weak symbol (`__attribute__((weak))`) is a GNU extension,
// MSVC -- which builds every test binary on Windows -- does not have it, and ld64 refuses a weak
// reference no library defines. A binary of its own needs neither.
//
// The options are read by tests/fuzz_test.cpp (`fuzz_sweep_arguments`), which is where their
// meaning is documented.

#include "utilities/metadata.h"
#include "utilities/names.h"

#include "lexer/lexer.h"
#include "lexer/token.h"
#include "utilities/strings.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace lython {

// the sweep options of the fuzzer, taken out of `argv` and returned to Catch2 (tests/fuzz_test.cpp)
std::vector<char*> fuzz_sweep_arguments(int argc, char* argv[]);

}  // namespace lython

int main(int argc, char* argv[]) {
    using namespace lython;

    // the two sweep options are read off the command line and gone from what Catch2 is given
    std::vector<char*> args = fuzz_sweep_arguments(argc, argv);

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