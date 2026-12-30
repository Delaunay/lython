#define CATCH_CONFIG_RUNNER
#include <catch2/catch_all.hpp>

#include "utilities/metadata.h"
#include "utilities/names.h"

#include "lexer/lexer.h"

#include <cstdlib>
#include <string>

int main(int argc, char* argv[]) {
    using namespace lython;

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