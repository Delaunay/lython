
#include <catch2/catch_all.hpp>

// Kiwi
#include "lexer/lexer.h"
#include "utilities/strings.h"

// Testing
// #include "cases.h"
#include "cases_sample.h"
#include "libtest.h"

using namespace lython;

String lex_it(String code) {
    StringBuffer reader(code);
    Lexer        lex(reader);

    StringStream ss;
    lex.print(ss);
    auto str =  ss.str();;

    std::cout << str << "\n";
    return str;
}

#define TEST_LEXING(code) \
    SECTION(#code) { REQUIRE(strip(lex_it(code())) == strip(code())); }

TEST_CASE("Lexer") {
    CODE_SAMPLES(TEST_LEXING)
    IMPORT_TEST(TEST_LEXING)
}


TEST_CASE("Lexer_integer") {
    TEST_LEXING([](){ return "1"; })
}

TEST_CASE("Lexer_float") {
    TEST_LEXING([](){ return "1.0"; })
}

Array<Token> tokens_of(String code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    return lex.extract_token();
}

TEST_CASE("Lexer_float_leading_dot") {
    // .5 is a float, not the `.` operator
    for (String code: {".5", ".25e3", ".5j", "x[.5]"}) {
        INFO(code);
        REQUIRE(strip(lex_it(code)) == code);
    }
    Array<Token> toks = tokens_of("x = .5 + .25e3 + .5j");
    REQUIRE(toks[2].type() == tok_float);
    REQUIRE(toks[2].identifier() == ".5");
    REQUIRE(toks[4].type() == tok_float);
    REQUIRE(toks[6].type() == tok_imaginary);
    // attribute access is still an operator
    REQUIRE(tokens_of("a.b")[1].type() == tok_dot);
}

TEST_CASE("Lexer_string_source") {
    // the token holds the decoded value and the literal as written
    Array<Token> toks = tokens_of("x = 'a\\tb' + r\"\\d\" + b'\\x41\\u'");
    REQUIRE(toks[2].type() == tok_string);
    REQUIRE(toks[2].identifier() == "a\tb");
    REQUIRE(toks[2].source() == "'a\\tb'");
    REQUIRE(toks[2].begin_col() == 4);

    REQUIRE(toks[5].identifier() == "\\d");
    REQUIRE(toks[5].source() == "\"\\d\"");

    // bytes: \x is a byte, \u is not an escape
    REQUIRE(toks[8].identifier() == "A\\u");

    // invalid literals keep the literal as written for the diagnostics
    Array<Token> bad = tokens_of("x = 'abc\\xZZ'");
    REQUIRE(bad[2].type() == tok_incorrect);
    REQUIRE(bad[2].identifier() == "truncated \\xXX escape");
    REQUIRE(bad[2].source() == "'abc\\xZZ'");
    REQUIRE(strip(lex_it("x = 'abc\\xZZ'")) == "x = 'abc\\xZZ'");

    Array<Token> nonascii = tokens_of("b'\xc3\xa9'");
    REQUIRE(nonascii[1].type() == tok_incorrect);
    REQUIRE(nonascii[1].identifier() == "bytes can only contain ASCII literal characters");
}

/*
void run_testcase(String const &name, Array<TestCase> cases) {
    kwinfo("Testing {}", name);
    for (auto &c: cases) {
        REQUIRE(strip(lex_it(c.code)) == strip(c.code));
        kwinfo("<<<<<<<<<<<<<<<<<<<<<<<< DONE");
    }
}

#define GENTEST(name)                                               \
    TEMPLATE_TEST_CASE("PARSE_" #name, #name, name) {               \
        run_testcase(str(nodekind<TestType>()), name##_examples()); \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)

NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH

#undef GENTEST
*/
// Test pyramid: the lexer runs every input of the later stages
// (parser/sema/lowering cases, rvm programs)
Array<Token> tokenize(String const& code) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    return lex.extract_token();
}

String token_stream(Array<Token> const& tokens) {
    StringStream ss;
    for (Token const& tok: tokens) {
        ss << int(tok.type()) << ":" << tok.identifier() << " ";
    }
    return ss.str();
}

TEST_CASE("Lexer_Pipeline_Inputs") {
    for (PipelineInput const& input: pipeline_inputs()) {
        INFO(input.name << "\n" << input.code);

        Array<Token> tokens = tokenize(input.code);

        for (Token const& tok: tokens) {
            CHECK(tok.type() != tok_incorrect);
        }

        // lexing the unlexed output gives back the same tokens
        String unlexed;
        {
            StringBuffer reader(input.code);
            Lexer        lex(reader);
            StringStream ss;
            lex.print(ss);
            unlexed = ss.str();
        }
        INFO("unlexed:\n" << unlexed);
        CHECK(token_stream(tokenize(unlexed)) == token_stream(tokens));
    }
}

// Comments on their own line are printed back with the indentation of their block
TEST_CASE("Lexer_Unlex_Comments") {
    auto check = [](String const& code) {
        INFO(code);
        REQUIRE(lex_it(code) == code);
        REQUIRE(token_stream(tokenize(lex_it(code))) == token_stream(tokenize(code)));
    };

    check("def f():\n    # c\n    x = 1\n");
    check("def f():\n    x = 1\n    # c\n    y = 2\n");
    check("def f():\n    if a:\n        # c\n        x = 1\n    # d\n    y = 2\n");
    check("x = 1  # c\n");
    check("# c\nx = 1\n");
}
