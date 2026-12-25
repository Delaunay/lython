#include <catch2/catch_all.hpp>

#include "utilities/recursion.h"
#include "utilities/strings.h"

using namespace lython;

TEST_CASE("strings") {
    SECTION("join") {
        REQUIRE(join(".", Array<String>{"a", "b", "c"}) == "a.b.c");
        REQUIRE(join(".", Array<String>{"a", "b"}) == "a.b");
        REQUIRE(join(".", Array<String>{"a"}) == "a");
        REQUIRE(join(".", Array<String>{}) == "");
    }

    SECTION("strip") {
        REQUIRE(strip(" a.b ") == "a.b");
        REQUIRE(strip("\na.b\n") == "a.b");
        REQUIRE(strip("\ta.b \n\t") == "a.b");
        REQUIRE(strip("\ta. .b \n\t") == "a. .b");
        REQUIRE(strip("\n\ta. .b \n\n") == "a. .b");
    }

    SECTION("split") {
        REQUIRE(split('.', "a.b.c") == Array<String>{"a", "b", "c"});
        REQUIRE(split('.', "a") == Array<String>{"a"});
        REQUIRE(split('.', ".b.c") == Array<String>{"", "b", "c"});
        REQUIRE(split('.', "a..c") == Array<String>{"a", "", "c"});
        REQUIRE(split('.', "a.b.") == Array<String>{"a", "b", ""});
        REQUIRE(split('.', "..") == Array<String>{"", "", ""});
        REQUIRE(split('.', "") == Array<String>{""});
    }
}

// The stack left is measured on the real stack: under ASan (detect_stack_use_after_return) the
// locals are on a fake stack on the heap, a measure from their address said the stack was
// exhausted at the first check
TEST_CASE("stack_remaining") {
    std::size_t remaining = stack_remaining();
    REQUIRE(!stack_exhausted());
    REQUIRE(remaining > 0);
    REQUIRE_NOTHROW(check_recursion(1));

    // a deeper frame has less stack left
    auto deeper = [](auto& self, int depth) -> std::size_t {
        volatile char frame[1024];
        frame[0] = char(depth);
        std::size_t result = depth == 0 ? stack_remaining() : self(self, depth - 1);
        return result + std::size_t(frame[0]) * 0;
    };
    if (remaining != std::size_t(-1)) {
        REQUIRE(deeper(deeper, 16) < remaining);
    }
}
