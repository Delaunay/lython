#include <fstream>
#include <memory>
#include <string>

#include <catch2/catch_all.hpp>

#include "ast/complexity.h"
#include "ast/nodes.h"
#include "parser/parser.h"

#include "libtest.h"

using namespace lython;

// the records of a source, in source order. The module name is `test`: `function_complexity`
// prefixes every qualified name with the stem of the file the module was parsed from
Array<FunctionComplexity> parse_complexity(String const& code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);

    std::unique_ptr<Module> mod(parser.parse_module());
    REQUIRE(mod != nullptr);
    REQUIRE(!parser.has_errors());

    return function_complexity(mod.get(), "test.py");
}

std::string name_of(FunctionComplexity const& record) {
    return std::string(record.name.data(), record.name.size());
}

// the name without the module name (the stem of the file the module was parsed from): the
// records of a source read from a string are named `test.f`, the ones of a case file
// `complexity.f`
std::string short_name(FunctionComplexity const& record) {
    std::string full = name_of(record);
    // the module name is the first component of the qualified name, up to the first dot: a
    // lambda of the module is `<lambda>`, a lambda of the function `f` is `f.<lambda>`
    std::string::size_type dot = full.find('.');
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

// the record of the function of that name (the module name is not written): `C.method`,
// `outer.inner`, `f.<lambda>`
FunctionComplexity const* record_of(Array<FunctionComplexity> const& records,
                                    std::string const& name) {
    for (FunctionComplexity const& record: records) {
        if (short_name(record) == name) {
            return &record;
        }
    }
    FAIL("no function named '" << name << "'");
    return nullptr;
}

// the complexity of the first function of that name (the module name is not written)
int complexity_of(Array<FunctionComplexity> const& records, std::string const& name) {
    FunctionComplexity const* record = record_of(records, name);
    return record == nullptr ? -1 : record->complexity;
}

// the records of tests/cases/complexity/complexity.py, the file `lython complexity` is run on
Array<FunctionComplexity> case_file_records() {
    // the case file is a lython case: its `# >` header and its `# >> code::` line are not python,
    // `lython complexity` skips them too (see src/cli/commands/complexity.cpp). The path is the
    // one of the source tree, wherever the binary is run from
    String path = "tests/cases/complexity/complexity.py";
    if (!std::ifstream(path.c_str()).good()) {
        // the test binaries are run from build/build/Debug
        path = "../../../tests/cases/complexity/complexity.py";
    }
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
    REQUIRE(!code.empty());
    // parsed and measured the way the CLI does it: the module name is the stem of the path of
    // the case file
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    std::unique_ptr<Module> mod(parser.parse_module());
    REQUIRE(mod != nullptr);
    REQUIRE(!parser.has_errors());
    return function_complexity(mod.get(), "complexity.py");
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
        // a function that only holds a nested one has no decision of its own
        {"C.nested_outer", 1},
        {"C.nested_outer.nested_inner", 2},
        {"outer", 1},
        {"outer.inner", 2},
        // the lambdas of the module are `complexity.<lambda>`, checked below
    };
    // one record per function and method, plus the two lambdas of the module
    REQUIRE(records.size() == 35);

    for (auto const& [name, complexity]: expected) {
        FunctionComplexity const* record = record_of(records, name);
        if (record == nullptr) {
            WARN("function " << name << " (first record " << name_of(records[0]) << ")");
            continue;
        }
        CHECK(record->complexity == complexity);
    }

    // the two lambdas of the module are `complexity.<lambda>`: the module is their scope
    CHECK(name_of(records[33]) == "complexity.<lambda>");
    CHECK(name_of(records[34]) == "complexity.<lambda>");
    // a lambda is a function of its own, base 1; the second one has a conditional expression
    CHECK(records[33].complexity == 1);
    CHECK(records[34].complexity == 2);
}

// ---------------------------------------------------------------------------
// one test case per construct: a rule that stops counting shows up as one failing case, not as
// a failure of the first `REQUIRE` of a big test case
// ---------------------------------------------------------------------------

TEST_CASE("Complexity_If") {
    Array<FunctionComplexity> records = parse_complexity(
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
        "def elif_with_a_nested_if():\n"
        "    if x:\n"
        "        pass\n"
        "    elif y:\n"
        "        if z:\n"
        "            pass\n"
        "        else:\n"
        "            pass\n"
        "    else:\n"
        "        pass\n");

    CHECK(complexity_of(records, "single_if") == 2);
    // the `else:` of an if is not a decision
    CHECK(complexity_of(records, "if_else") == 2);
    // an `elif` is one decision of its own
    CHECK(complexity_of(records, "if_elif_else") == 4);
    // the `if` of an `elif` block is one too, its `else:` is not
    CHECK(complexity_of(records, "elif_with_a_nested_if") == 4);
}

// an `elif` is written at the depth of the `if` it belongs to and it is not a statement of the
// body: the chain of four `return`s of `elifs` is four statements, not five
TEST_CASE("Complexity_Elif_Length") {
    Array<FunctionComplexity> records = parse_complexity(
        "def elifs():\n"
        "    if x:\n"
        "        return 1\n"
        "    elif y:\n"
        "        return 2\n"
        "    elif z:\n"
        "        return 3\n"
        "    else:\n"
        "        return 4\n");

    CHECK(complexity_of(records, "elifs") == 4);
    // the statements of the body: the `if`, the `return` of each `elif`, the `return` of the
    // `else` (an `elif` is not a statement of its own)
    CHECK(records[0].statements == 5);
    // the `return`s of the blocks of the `if` / `elif` chain are two blocks deep: the body of the
    // function is 1, the body of the `if` is 2 (an `elif` is written at the depth of its `if`)
    CHECK(records[0].depth == 2);
}

// the depth is counted from the function itself: the statements of its body are at depth 1 and
// the body of every block statement is one deeper. It does not depend on the visitor's own
// recursion depth, and not on where the function is written (a method, a nested function and the
// same function of a module have the same depth for the same body)
TEST_CASE("Complexity_Depth") {
    Array<FunctionComplexity> records = parse_complexity(
        "def three_blocks():\n"
        "    if a:\n"
        "        if b:\n"
        "            if c:\n"
        "                return 1\n"
        "\n"
        "def blocks_of_kinds():\n"
        "    if a:\n"
        "        for i in xs:\n"
        "            while b:\n"
        "                x = 1\n"
        "\n"
        "def with_and_try():\n"
        "    with open(\"f\") as f:\n"
        "        try:\n"
        "            pass\n"
        "        except ValueError:\n"
        "            pass\n"
        "\n"
        "def flat():\n"
        "    if a:\n"
        "        pass\n"
        "\n"
        "def no_block():\n"
        "    return 1\n");

    // three blocks inside the body: 1 + 3
    CHECK(complexity_of(records, "three_blocks") == 4);
    CHECK(record_of(records, "three_blocks")->depth == 4);
    // the same for a `for` in a `while` in an `if`
    CHECK(record_of(records, "blocks_of_kinds")->depth == 4);
    // a `with` and a `try` are blocks too
    CHECK(record_of(records, "with_and_try")->depth == 3);
    // one block: the statement of its body is one deeper than the body of the function
    CHECK(record_of(records, "flat")->depth == 2);
    // no block at all: the body of the function is depth 1
    CHECK(record_of(records, "no_block")->depth == 1);
}

// the depth of the same body does not depend on where the function is written: a method of a
// class, a nested function and a function of the module all get the same number
TEST_CASE("Complexity_Depth_Is_Relative_To_The_Function") {
    Array<FunctionComplexity> records = parse_complexity(
        "def plain():\n"
        "    if a:\n"
        "        return 1\n"
        "\n"
        "class C:\n"
        "    def method(self):\n"
        "        if a:\n"
        "            return 1\n"
        "\n"
        "def outer():\n"
        "    def inner():\n"
        "        if a:\n"
        "            return 1\n"
        "\n"
        "top = lambda: (lambda: 1)");

    CHECK(record_of(records, "plain")->depth == 2);
    CHECK(record_of(records, "C.method")->depth == 2);
    CHECK(record_of(records, "outer.inner")->depth == 2);
    // a lambda has no block of its own: its body is at depth 1, like the body of a function
    CHECK(record_of(records, "<lambda>")->depth == 1);
    CHECK(record_of(records, "<lambda>.<lambda>")->depth == 1);
}

TEST_CASE("Complexity_Loops") {
    Array<FunctionComplexity> records = parse_complexity(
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
        "                pass\n"
        "\n"
        "async def async_for():\n"
        "    async for i in it:\n"
        "        pass\n");

    CHECK(complexity_of(records, "while_loop") == 2);
    // the `else:` of a loop is not a decision
    CHECK(complexity_of(records, "while_else") == 2);
    CHECK(complexity_of(records, "for_loop") == 2);
    CHECK(complexity_of(records, "for_else") == 2);
    CHECK(complexity_of(records, "nested_loops") == 4);
    // an `async for` is a loop of its own
    CHECK(complexity_of(records, "async_for") == 2);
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
    CHECK(complexity_of(records, "try_except") == 2);
    CHECK(complexity_of(records, "try_two_handlers") == 3);
    // the `else:` and the `finally:` of a try are not decisions
    CHECK(complexity_of(records, "try_else_finally") == 2);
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
        "            pass\n"
        "\n"
        "def match_star_wildcard():\n"
        "    match x:\n"
        "        case [1]:\n"
        "            pass\n"
        "        case *_:\n"
        "            pass\n"
        "\n"
        "def match_wildcard_not_last():\n"
        "    match x:\n"
        "        case _:\n"
        "            pass\n"
        "        case 1:\n"
        "            pass\n");

    CHECK(complexity_of(records, "match_case") == 3);
    // a case of a pattern and its guard: two decisions
    CHECK(complexity_of(records, "match_guard") == 3);
    // a *final* wildcard case is not a decision
    CHECK(complexity_of(records, "match_wildcard") == 2);
    CHECK(complexity_of(records, "match_star_wildcard") == 2);
    // only a final wildcard is exempt: the one written first is a decision
    CHECK(complexity_of(records, "match_wildcard_not_last") == 3);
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
        "    return a if x else b\n"
        "\n"
        "def boolop_in_a_return():\n"
        "    return a and b or c\n"
        "\n"
        "def ifexp_in_an_assignment():\n"
        "    x = 1 if a else 2\n"
        "\n"
        "def boolop_in_a_call_argument():\n"
        "    return f(a and b, c)\n");

    // the `if` and the first operand of the `and`
    CHECK(complexity_of(records, "and_or") == 3);
    // the `if`, two operands beyond the first
    CHECK(complexity_of(records, "and_or_three") == 4);
    CHECK(complexity_of(records, "conditional_expression") == 2);
    // an expression of a statement is walked too: `and or` is two decisions
    CHECK(complexity_of(records, "boolop_in_a_return") == 3);
    CHECK(complexity_of(records, "ifexp_in_an_assignment") == 2);
    CHECK(complexity_of(records, "boolop_in_a_call_argument") == 2);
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
        "    return (i for i in range(10))\n"
        "\n"
        "def comprehension_in_an_assignment():\n"
        "    xs = [i for i in range(10) if i]\n"
        "    return xs\n");

    CHECK(complexity_of(records, "comprehension") == 2);
    CHECK(complexity_of(records, "comprehension_if") == 3);
    CHECK(complexity_of(records, "comprehension_two_gens") == 3);
    CHECK(complexity_of(records, "comprehension_ifs") == 4);
    CHECK(complexity_of(records, "dict_comprehension") == 2);
    CHECK(complexity_of(records, "set_comprehension") == 2);
    CHECK(complexity_of(records, "generator_expression") == 2);
    // a comprehension of an assignment is walked too
    CHECK(complexity_of(records, "comprehension_in_an_assignment") == 3);
}

// the element of a comprehension is walked once: a decision written in it is counted once, and
// a lambda written in it gets one record and not two
TEST_CASE("Complexity_Comprehension_Element") {
    Array<FunctionComplexity> records = parse_complexity(
        "def element_ifexp():\n"
        "    return [x if y else 0 for x in xs]\n"
        "\n"
        "def element_boolop():\n"
        "    return (x and y for x in xs if x or y)\n"
        "\n"
        "def element_comprehension():\n"
        "    return [[a for a in x] for x in xs]\n"
        "\n"
        "def element_lambda():\n"
        "    return [lambda: x for x in xs]\n"
        "\n"
        "def dict_element():\n"
        "    return {k: v if p else q for k, v in items}\n");

    // the `for` clause and the conditional expression of the element
    CHECK(complexity_of(records, "element_ifexp") == 3);
    // the `for`, the `if` of the clause, the two operands beyond the first of each `and` / `or`
    CHECK(complexity_of(records, "element_boolop") == 5);
    // the two `for` clauses, the element is walked once
    CHECK(complexity_of(records, "element_comprehension") == 3);
    // a comprehension in an assignment is walked too
    CHECK(complexity_of(records, "dict_element") == 3);

    // the lambda of the element has one record of its own, not two
    int lambdas = 0;
    for (FunctionComplexity const& record: records) {
        if (name_of(record).find("<lambda>") != std::string::npos) {
            lambdas += 1;
        }
    }
    CHECK(lambdas == 1);
    // its record is the one of the lambda, at its own line
    FunctionComplexity const* lambda = record_of(records, "element_lambda.<lambda>");
    REQUIRE(lambda != nullptr);
    CHECK(lambda->complexity == 1);
    CHECK(lambda->lineno == 11);
}

TEST_CASE("Complexity_Assert_With") {
    Array<FunctionComplexity> records = parse_complexity(
        "def assertion():\n"
        "    assert x\n"
        "\n"
        "def with_statement():\n"
        "    with open(\"f\") as f:\n"
        "        pass\n"
        "\n"
        "async def async_with():\n"
        "    async with f() as g:\n"
        "        pass\n");

    // radon counts an assert, mccabe does not: we follow radon
    CHECK(complexity_of(records, "assertion") == 2);
    // a `with` is not a decision
    CHECK(complexity_of(records, "with_statement") == 1);
    CHECK(complexity_of(records, "async_with") == 1);
}

TEST_CASE("Complexity_Lambda_In_A_Call") {
    // a lambda of a call argument is a function of its own, named after the function that holds
    // it; the decision of its body is not part of the complexity of that function
    Array<FunctionComplexity> records = parse_complexity(
        "def holder():\n"
        "    return f(lambda x: x and y, g(1))\n");

    REQUIRE(records.size() == 2);
    REQUIRE(short_name(records[0]) == "holder");
    // the lambda of the function `f` is `f.<lambda>`, the module name is not written twice
    REQUIRE(name_of(records[1]) == "test.holder.<lambda>");
    CHECK(records[0].complexity == 1);
    CHECK(records[1].complexity == 2);
    // the lambda is written after the `return` of the function that holds it
    CHECK(records[1].lineno >= records[0].lineno);
}

// the name of a lambda is the scope it is written in, joined with dots: `mod.<lambda>` at the
// top level, `mod.f.<lambda>` in a function, `mod.f.<lambda>.<lambda>` in a lambda of a lambda
TEST_CASE("Complexity_Lambda_Names") {
    Array<FunctionComplexity> records = parse_complexity(
        "def f(xs):\n"
        "    return sorted(xs, key=lambda v: v and 1)\n"
        "\n"
        "def lam2():\n"
        "    return lambda: (lambda: 1)\n"
        "\n"
        "top = lambda: 1\n");

    // the two lambdas of `lam2` (the inner one is written when the outer one ends, so it comes
    // first) and the one of `f`; the lambda of the module is last
    REQUIRE(records.size() == 6);
    CHECK(name_of(records[0]) == "test.f");
    CHECK(name_of(records[1]) == "test.f.<lambda>");
    CHECK(name_of(records[2]) == "test.lam2");
    CHECK(name_of(records[3]) == "test.lam2.<lambda>.<lambda>");
    CHECK(name_of(records[4]) == "test.lam2.<lambda>");
    CHECK(name_of(records[5]) == "test.<lambda>");
    // the decision of the body of a lambda is not part of the complexity of the function that
    // holds it (radon folds it into that function, lython gives it its own record)
    CHECK(complexity_of(records, "f") == 1);
    CHECK(complexity_of(records, "f.<lambda>") == 2);
}

// a lambda of the module is named after the module: `mod.<lambda>`, not `mod.mod.<lambda>`
TEST_CASE("Complexity_Lambda_Of_The_Module") {
    Array<FunctionComplexity> records = parse_complexity("top = lambda: 1\n");

    REQUIRE(records.size() == 1);
    CHECK(name_of(records[0]) == "test.<lambda>");
    CHECK(records[0].complexity == 1);
}

// a nested `def` written between two decisions does not lose the ones before it
TEST_CASE("Complexity_Nested_Def_Keeps_The_Outer_Count") {
    Array<FunctionComplexity> records = parse_complexity(
        "def outer():\n"
        "    if a:\n"
        "        pass\n"
        "    def inner():\n"
        "        pass\n"
        "    while b:\n"
        "        pass\n"
        "    return a and b\n"
        "\n"
        "def outer_of_a_class():\n"
        "    class Inner:\n"
        "        def method(self):\n"
        "            if x:\n"
        "                pass\n"
        "    if y:\n"
        "        pass\n"
        "    return y\n");

    // the `if`, the `while` and the `and` of `outer`: the nested `def` costs nothing
    CHECK(complexity_of(records, "outer") == 4);
    CHECK(complexity_of(records, "outer.inner") == 1);
    // the statements of `outer`: the `if`, the `def`, the `while`, the `return`, and the `pass`
    // of the body of the `if` (the `pass` of the nested function belongs to `outer.inner`)
    CHECK(short_name(records[0]) == "outer");
    CHECK(short_name(records[1]) == "outer.inner");
    CHECK(records[0].statements == 6);
    // a nested class does not reset the count of the function that holds it either
    CHECK(complexity_of(records, "outer_of_a_class") == 2);
    CHECK(complexity_of(records, "outer_of_a_class.Inner.method") == 2);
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
    CHECK(complexity_of(records, "everything") == 6);
}

TEST_CASE("Complexity_Comments_Are_Not_Statements") {
    // a comment line of a body is written in that body by the parser as an `Expr` holding a
    // `Comment`: it is neither a statement of the function nor a decision
    Array<FunctionComplexity> records = parse_complexity(
        "def commented():\n"
        "    # one\n"
        "    # two\n"
        "    # three\n"
        "    return 1\n"
        "\n"
        "def commented_in_a_block():\n"
        "    if x:\n"
        "        # a comment of the block\n"
        "        pass\n"
        "    # a comment of the body\n"
        "    return x\n");

    // one statement: the `return`
    CHECK(record_of(records, "commented")->statements == 1);
    CHECK(complexity_of(records, "commented") == 1);
    // the `if` and the `pass` of its body, the `return`: the comments are not counted
    CHECK(record_of(records, "commented_in_a_block")->statements == 3);
    CHECK(complexity_of(records, "commented_in_a_block") == 2);
}

TEST_CASE("Complexity_Rank") {
    // radon's bands
    CHECK(complexity_rank(1) == 'A');
    CHECK(complexity_rank(5) == 'A');
    CHECK(complexity_rank(6) == 'B');
    CHECK(complexity_rank(10) == 'B');
    CHECK(complexity_rank(11) == 'C');
    CHECK(complexity_rank(20) == 'C');
    CHECK(complexity_rank(21) == 'D');
    CHECK(complexity_rank(30) == 'D');
    CHECK(complexity_rank(31) == 'E');
    CHECK(complexity_rank(40) == 'E');
    CHECK(complexity_rank(41) == 'F');
    CHECK(complexity_rank(100) == 'F');

    Array<FunctionComplexity> records = parse_complexity("def plain():\n    pass\n");
    REQUIRE(records.size() == 1);
    CHECK(records[0].rank == 'A');
    CHECK(records[0].complexity == 1);
    CHECK(records[0].lineno == 1);
    CHECK(std::string(records[0].file.data(), records[0].file.size()) == "test.py");
}

TEST_CASE("Complexity_Qualified_Name") {
    // the module name comes first: `mod.C.f`, the module being the stem of the file
    Array<FunctionComplexity> records = parse_complexity(
        "class C:\n"
        "    def method(self):\n"
        "        if x:\n"
        "            pass\n");

    REQUIRE(records.size() == 1);
    CHECK(name_of(records[0]) == "test.C.method");
    CHECK(short_name(records[0]) == "C.method");
    CHECK(records[0].complexity == 2);
}
