#include <catch2/catch_test_macros.hpp>
#include "doctest/runner.h"
#include "diagnostics.h"
#include "lexer/lexer.h"
#include "lexer/buffer.h"
#include "parser/parser.h"
#include "rvm/library.h"
#include "sema/importlib.h"
#include "sema/sema.h"
#include <fstream>
#include <iostream>
#include <iterator>

using namespace lython;
static String to_string(std::string const& s) { return String(s.begin(), s.end()); }

TEST_CASE("doctest_debug_probe", "[doctest]") {
    std::string path = "tests/cases/doctest/checked.py";
    std::ifstream in(path);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    String code = to_string(text);
    ImportLib* lib = ImportLib::instance();
    lib->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };
    StringBuffer parsed(code, to_string(path));
    Lexer lex(parsed);
    Parser parser(lex);
    std::unique_ptr<Module> tree(parser.parse_module());
    REQUIRE_FALSE(parser.has_errors());
    GCObject* previous_owner = GCObject::shared_owner();
    GCObject::shared_owner() = tree.get();
    StringBuffer printing(code, to_string(path));
    Lexer print_lex(printing);
    Bindings bindings;
    {
        SemanticAnalyser sema(lib);
        sema.own = tree.get();
        sema.exec(tree.get(), 0);
        bindings = sema.bindings;
    }
    GCObject::shared_owner() = previous_owner;

    auto blocks = doctests_in_file(path);
    REQUIRE(blocks.size() == 6);
    auto records = check_doctest_block(blocks[0], bindings, &print_lex);
    for (Diagnostic const& d : records) {
        std::cout << "DOC " << d.line << " | " << std::string(d.message.data(), d.message.size())
                  << "\n";
    }
}
