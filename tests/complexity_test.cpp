#include <fstream>
#include <memory>
#include <string>

#include <catch2/catch_all.hpp>

#include "ast/complexity.h"
#include "ast/nodes.h"
#include "parser/parser.h"

#include "libtest.h"

using namespace lython;

// the records of a source, in source order
Array<FunctionComplexity> parse_complexity(String const& code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    std::unique_ptr<Module> mod(parser.parse_module());
    REQUIRE(mod != nullptr);
    REQUIRE(!parser.has_errors());

    return function_complexity(mod.get(), "<test>");
}

std::string name_of(FunctionComplexity const& record) {
    return std::string(record.name.data(), record.name.size());
}

// the complexity of the first function of that name
int complexity_of(Array<FunctionComplexity> const& records, std::string const& name) {
    for (FunctionComplexity const& record: records) {
        if (name_of(record) == name) {
            return record.complexity;
        }
    }
    FAIL("no function named '" << name << "'");
    return -1;
}

TEST_CASE("Complexity") {
    Array<FunctionComplexity> records = parse_complexity(
        "def plain():\n"
        "    x = 1\n"
        "    return x\n"
        "\n"
        "def single_if():\n"
        "    if x:\n"
        "        pass\n"
        "\n"
        "def if_else():\n"
        "    if x:\n"
        "        pass\n"
        "    else:\n"
        "        pass\n"
        "\n"
        "def if_elif_else():\n"
        "    if x:\n"
        "        pass\n"
        "    elif y:\n"
        "        pass\n"
        "    elif z:\n"
        "        pass\n"
        "    else:\n"
        "        pass\n"
        "\n"
        "def while_loop():\n"
        "    while x:\n"
        "        pass\n"
        "\n"
        "def while_else():\n"
        "    while x:\n"
        "        pass\n"
        "    else:\n"
        "        pass\n"
        "\n"
        "def for_loop():\n"
        "    for i in range(10):\n"
        "        pass\n"
        "\n"
        "def for_else():\n"
        "    for i in range(10):\n"
        "        pass\n"
        "    else:\n"
        "        pass\n"
        "\n"
        "def nested_loops():\n"
        "    for i in range(10):\n"
        "        while x:\n"
        "            for j in range(10):\n"
        "                pass\n");

    REQUIRE(complexity_of(records, "plain") == 1);
    REQUIRE(complexity_of(records, "single_if") == 2);
    // the `else:` of an if is not a decision
    REQUIRE(complexity_of(records, "if_else") == 2);
    // an `elif` is one decision of its own
    REQUIRE(complexity_of(records, "if_elif_else") == 4);
    REQUIRE(complexity_of(records, "while_loop") == 2);
    // the `else:` of a loop is not a decision
    REQUIRE(complexity_of(records, "while_else") == 2);
    REQUIRE(complexity_of(records, "for_loop") == 2);
    REQUIRE(complexity_of(records, "for_else") == 2);
    REQUIRE(complexity_of(records, "nested_loops") == 4);
}

TEST_CASE("Complexity_Try") {
    Array<FunctionComplexity> records = parse_complexity(
        "def try_except():\n"
        "    try:\n"
        "        pass\n"
        "    except ValueError:\n"
        "        pass\n"
        "\n"
        "def try_two_handlers():\n"
        "    try:\n"
        "        pass\n"
        "    except ValueError:\n"
        "        pass\n"
        "    except TypeError:\n"
        "        pass\n"
        "\n"
        "def try_else_finally():\n"
        "    try:\n"
        "        pass\n"
        "    except ValueError:\n"
        "        pass\n"
        "    else:\n"
        "        pass\n"
        "    finally:\n"
        "        pass\n");

    // the `try:` itself is not a decision, each handler is one
    REQUIRE(complexity_of(records, "try_except") == 2);
    REQUIRE(complexity_of(records, "try_two_handlers") == 3);
    // the `else:` and the `finally:` of a try are not decisions
    REQUIRE(complexity_of(records, "try_else_finally") == 2);
}

TEST_CASE("Complexity_Match") {
    Array<FunctionComplexity> records = parse_complexity(
        "def match_case():\n"
        "    match x:\n"
        "        case 1:\n"
        "            pass\n"
        "        case 2:\n"
        "            pass\n"
        "\n"
        "def match_guard():\n"
        "    match x:\n"
        "        case 1 if x:\n"
        "            pass\n"
        "\n"
        "def match_wildcard():\n"
        "    match x:\n"
        "        case 1:\n"
        "            pass\n"
        "        case _:\n"
        "            pass\n");

    REQUIRE(complexity_of(records, "match_case") == 3);
    // a case of a pattern and its guard: two decisions
    REQUIRE(complexity_of(records, "match_guard") == 3);
    // a wildcard case is not a decision
    REQUIRE(complexity_of(records, "match_wildcard") == 2);
}

TEST_CASE("Complexity_Boolop") {
    Array<FunctionComplexity> records = parse_complexity(
        "def and_or():\n"
        "    if x and y:\n"
        "        pass\n"
        "\n"
        "def and_or_three():\n"
        "    if x and y or z:\n"
        "        pass\n"
        "\n"
        "def conditional_expression():\n"
        "    return a if x else b\n");

    // the `if` and the first operand of the `and`
    REQUIRE(complexity_of(records, "and_or") == 3);
    // the `if`, two operands beyond the first
    REQUIRE(complexity_of(records, "and_or_three") == 4);
    REQUIRE(complexity_of(records, "conditional_expression") == 2);
}

TEST_CASE("Complexity_Comprehension") {
    Array<FunctionComplexity> records = parse_complexity(
        "def comprehension():\n"
        "    return [i for i in range(10)]\n"
        "\n"
        "def comprehension_if():\n"
        "    return [i for i in range(10) if i]\n"
        "\n"
        "def comprehension_two_gens():\n"
        "    return [i for i in range(10) for j in range(10)]\n"
        "\n"
        "def comprehension_ifs():\n"
        "    return [i for i in range(10) if i if i > 1]\n"
        "\n"
        "def dict_comprehension():\n"
        "    return {i: i for i in range(10)}\n"
        "\n"
        "def set_comprehension():\n"
        "    return {i for i in range(10)}\n"
        "\n"
        "def generator_expression():\n"
        "    return (i for i in range(10))\n");

    REQUIRE(complexity_of(records, "comprehension") == 2);
    REQUIRE(complexity_of(records, "comprehension_if") == 3);
    REQUIRE(complexity_of(records, "comprehension_two_gens") == 3);
    REQUIRE(complexity_of(records, "comprehension_ifs") == 4);
    REQUIRE(complexity_of(records, "dict_comprehension") == 2);
    REQUIRE(complexity_of(records, "set_comprehension") == 2);
    REQUIRE(complexity_of(records, "generator_expression") == 2);
}

TEST_CASE("Complexity_Assert_With") {
    Array<FunctionComplexity> records = parse_complexity(
        "def assertion():\n"
        "    assert x\n"
        "\n"
        "def with_statement():\n"
        "    with open(\"f\") as f:\n"
        "        pass\n");

    // radon counts an assert, mccabe does not: we follow radon
    REQUIRE(complexity_of(records, "assertion") == 2);
    // a `with` is not a decision
    REQUIRE(complexity_of(records, "with_statement") == 1);
}

TEST_CASE("Complexity_Everything") {
    Array<FunctionComplexity> records = parse_complexity(
        "def everything():\n"
        "    if x and y:\n"
        "        for i in range(10):\n"
        "            try:\n"
        "                pass\n"
        "            except ValueError:\n"
        "                pass\n"
        "    return i if x else 0\n");

    // 1 + the if + the and + the for + the handler + the conditional expression
    REQUIRE(complexity_of(records, "everything") == 6);
}

TEST_CASE("Complexity_Names") {
    Array<FunctionComplexity> records = parse_complexity(
        "class C:\n"
        "    def method(self):\n"
        "        if x:\n"
        "            pass\n"
        "\n"
        "    def nested_outer(self):\n"
        "        def nested_inner():\n"
        "            while x:\n"
        "                pass\n"
        "        return nested_inner\n"
        "\n"
        "def outer():\n"
        "    def inner():\n"
        "        if x:\n"
        "            pass\n"
        "    return inner\n"
        "\n"
        "f = lambda: 1\n"
        "g = lambda x: x if x else 0\n");

    // a method is `C.method`, a nested function is `outer.inner`, a lambda is `<lambda>`.
    // the records are in source order
    REQUIRE(name_of(records[0]) == "C.method");
    REQUIRE(name_of(records[1]) == "C.nested_outer");
    REQUIRE(name_of(records[2]) == "C.nested_outer.nested_inner");
    REQUIRE(name_of(records[3]) == "outer");
    REQUIRE(name_of(records[4]) == "outer.inner");
    REQUIRE(name_of(records[5]) == "<lambda>");
    REQUIRE(name_of(records[6]) == "<lambda>");

    // a nested function is measured on its own
    REQUIRE(complexity_of(records, "C.method") == 2);
    REQUIRE(complexity_of(records, "C.nested_outer") == 1);
    REQUIRE(complexity_of(records, "C.nested_outer.nested_inner") == 2);
    REQUIRE(complexity_of(records, "outer") == 1);
    REQUIRE(complexity_of(records, "outer.inner") == 2);

    // a lambda is a function of its own, base 1
    REQUIRE(records[5].complexity == 1);
    REQUIRE(records[6].complexity == 2);
}

TEST_CASE("Complexity_Length_Depth") {
    Array<FunctionComplexity> records = parse_complexity(
        "def flat():\n"
        "    x = 1\n"
        "    y = 2\n"
        "    return x + y\n"
        "\n"
        "def deep():\n"
        "    for i in range(10):\n"
        "        while x:\n"
        "            if y:\n"
        "                pass\n");

    REQUIRE(records[0].statements == 3);
    REQUIRE(records[0].depth == 1);
    // the body of `deep` is the `for`, whose body is the `while`, whose body is the `if`:
    // four statements, the deepest three levels inside the body
    REQUIRE(records[1].statements == 4);
    REQUIRE(records[1].depth == 3);
}

TEST_CASE("Complexity_Rank") {
    REQUIRE(complexity_rank(1) == 'A');
    REQUIRE(complexity_rank(5) == 'A');
    REQUIRE(complexity_rank(6) == 'B');
    REQUIRE(complexity_rank(10) == 'B');
    REQUIRE(complexity_rank(11) == 'C');
    REQUIRE(complexity_rank(20) == 'C');
    REQUIRE(complexity_rank(21) == 'D');
    REQUIRE(complexity_rank(30) == 'D');
    REQUIRE(complexity_rank(31) == 'E');
    REQUIRE(complexity_rank(40) == 'E');
    REQUIRE(complexity_rank(41) == 'F');
    REQUIRE(complexity_rank(100) == 'F');

    Array<FunctionComplexity> records = parse_complexity("def plain():\n    pass\n");
    REQUIRE(records.size() == 1);
    REQUIRE(records[0].rank == 'A');
    REQUIRE(records[0].complexity == 1);
    REQUIRE(records[0].lineno == 1);
    REQUIRE(std::string(records[0].file.data(), records[0].file.size()) == "<test>");
}

// the records of tests/cases/complexity/complexity.py, the file `lython complexity` is run on
Array<FunctionComplexity> case_file_records() {
    String path = "tests/cases/complexity/complexity.py";
    std::ifstream file(path.c_str());
    REQUIRE(file.good());

    Array<FunctionComplexity> records;
    String                    code;
    std::string               line;
    while (std::getline(file, line)) {
        // the case headers of the case files are not python
        if (line.rfind("#", 0) == 0) {
            continue;
        }
        code += line + "\n";
    }
    return parse_complexity(code);
}

TEST_CASE("Complexity_Case_File") {
    // tests/cases/complexity/complexity.py: one function per construct
    Array<FunctionComplexity> records = case_file_records();

    std::map<std::string, int> expected = {
        {"plain", 1},
        {"single_if", 2},
        {"if_else", 2},
        {"if_elif_else", 4},
        {"while_loop", 2},
        {"while_else", 2},
        {"for_loop", 2},
        {"for_else", 2},
        {"nested_loops", 4},
        {"try_except", 2},
        {"try_two_handlers", 3},
        {"try_else_finally", 2},
        {"match_case", 3},
        {"match_guard", 3},
        {"match_wildcard", 2},
        {"and_or", 3},
        {"and_or_three", 4},
        {"conditional_expression", 2},
        {"comprehension", 2},
        {"comprehension_if", 3},
        {"comprehension_two_gens", 3},
        {"comprehension_ifs", 4},
        {"dict_comprehension", 2},
        {"set_comprehension", 2},
        {"generator_expression", 2},
        {"assertion", 2},
        {"with_statement", 1},
        {"everything", 6},
        {"C.method", 2},
        {"C.nested_outer", 1},
        {"C.nested_outer.nested_inner", 2},
        {"outer", 1},
        {"outer.inner", 2},
    };

    REQUIRE(records.size() == expected.size() + 2);  // the two lambdas too

    for (auto const& [name, complexity]: expected) {
        REQUIRE(complexity_of(records, name) == complexity);
    }
}