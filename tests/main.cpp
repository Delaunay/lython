#define CATCH_CONFIG_RUNNER
#include <catch2/catch_all.hpp>

#include "utilities/metadata.h"
#include "utilities/names.h"

#include "lexer/lexer.h"
#include "lexer/token.h"
#include "utilities/strings.h"

#include <cstdlib>
#include <string>

int main(int argc, char* argv[]) {
    using namespace lython;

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

    int result = Catch::Session().run(argc, argv);

    return result;
}