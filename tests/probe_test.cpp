#include <catch2/catch_all.hpp>
#include "lexer/buffer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "utilities/strings.h"
using namespace lython;

static void probe(String const& code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module*      mod = parser.parse_module();
    REQUIRE(!parser.has_errors());
    SemanticAnalyser sema;
    sema.exec(mod, 0);
    std::cout << "CODE=[" << code << "] size=" << mod->body.size() << " errors=" << sema.errors.size()
              << " last=" << str(sema.bindings.bindings.back().type) << "\n";
    for (auto& e: sema.errors) { std::cout << "   " << e->what() << "\n"; }
    delete mod;
}

TEST_CASE("PROBE") {
    probe("match: int = 6\nmatch = [1, 2, 3]\nmatch[0] = \"a\"\nmatch = lambda x: x * 2\nmatch = 7\nmatch = [1]\nmatch = {\"a\": 1}\nmatch = lambda y: y\n");
    probe("match: int = 6\nmatch = [1, 2, 3]\nmatch[0] = \"a\"\nmatch = lambda x: x * 2\nmatch = 7\nmatch = [1]\nmatch = 8\n");
    probe("match: int = 6\nmatch = [1, 2, 3]\nmatch[0] = \"a\"\nmatch = lambda x: x * 2\nmatch = {\"a\": 1}\nmatch = 7\nmatch = [1]\n");
    probe("match: int = 6\nmatch = [1, 2, 3]\nmatch[0] = \"a\"\nmatch = lambda x: x * 2\nmatch = 7\nmatch = {\"a\": 1}\nmatch = 8\n");
    probe("match: int = 6\nmatch = [1, 2, 3]\nmatch[0] = \"a\"\nmatch = lambda x: x * 2\nmatch = 7\nmatch = [1]\nmatch = 8\nmatch = 9\n");
}
