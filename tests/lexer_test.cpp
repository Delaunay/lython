
#include <catch2/catch_all.hpp>

#include <filesystem>
#include <fstream>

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

    // an invalid literal starting a statement spans the literal as written
    Array<Token> first = tokens_of("'a\\xZZ' + 1");
    REQUIRE(first[0].type() == tok_incorrect);
    REQUIRE(first[0].begin_col() == 0);
    REQUIRE(first[0].end_col() == 7);

    Array<Token> nonascii = tokens_of("b'\xc3\xa9'");
    REQUIRE(nonascii[1].type() == tok_incorrect);
    REQUIRE(nonascii[1].identifier() == "bytes can only contain ASCII literal characters");
}

// Non ASCII identifiers: XID_Start XID_Continue*, NFKC normalized
TEST_CASE("Lexer_Unicode_Identifiers") {
    // ﬁ is fi, fullwidth x is x, e + combining acute is é, the identifier as written is kept
    Array<Token> toks = tokens_of("\xef\xac\x81 = \xef\xbd\x98 + e\xcc\x81 + \xc3\xa9t\xc3\xa9");
    REQUIRE(toks[0].type() == tok_identifier);
    REQUIRE(toks[0].identifier() == "fi");
    REQUIRE(toks[0].source() == "\xef\xac\x81");
    REQUIRE(toks[2].identifier() == "x");
    REQUIRE(toks[4].identifier() == "\xc3\xa9");
    REQUIRE(toks[6].identifier() == "\xc3\xa9t\xc3\xa9");
    REQUIRE(toks[6].source() == "\xc3\xa9t\xc3\xa9");

    // the keywords are not normalized: fullwidth `if` is the identifier `if`
    Array<Token> kw = tokens_of("\xef\xbd\x89\xef\xbd\x86 = 1");
    REQUIRE(kw[0].type() == tok_identifier);
    REQUIRE(kw[0].identifier() == "if");

    auto error_of = [](String const& code, std::size_t i) -> String {
        Array<Token> t = tokens_of(code);
        REQUIRE(t.size() > i);
        REQUIRE(t[i].type() == tok_incorrect);
        return t[i].identifier();
    };

    // € is not XID_Start / XID_Continue
    REQUIRE(error_of("\xe2\x82\xac = 1", 0) == "invalid character '\xe2\x82\xac' (U+20AC)");
    // the invalid identifier spans the bytes as written
    REQUIRE(tokens_of("\xe2\x82\xac = 1")[0].begin_col() == 0);
    REQUIRE(tokens_of("\xe2\x82\xac = 1")[0].end_col() == 3);
    REQUIRE(error_of("x = a\xe2\x82\xac\xc3\xa9 + 1", 2) == "invalid character '\xe2\x82\xac' (U+20AC)");
    // the fullwidth digit 1 is XID_Continue but not XID_Start
    REQUIRE(error_of("\xef\xbc\x91" "a = 1", 0) == "invalid character '\xef\xbc\x91' (U+FF11)");
    // no break space
    REQUIRE(error_of("x\xc2\xa0= 1", 0) == "invalid non-printable character U+00A0");
    REQUIRE(error_of("x = \x80", 2) == "invalid utf-8 byte 0x80");
    // 0xFF is char(EOF): it is not the end of the file
    REQUIRE(error_of("x = 1\xff\nprint(x)", 3) == "invalid utf-8 byte 0xFF");
    REQUIRE(error_of("x\xff = 1", 0) == "invalid utf-8 byte 0xFF");

    // the invalid identifier is printed back as written
    REQUIRE(strip(lex_it("x = a\xe2\x82\xac")) == "x = a\xe2\x82\xac");
}

// Like python, the whole file must be valid utf-8, string literals and comments included
TEST_CASE("Lexer_Invalid_Utf8_Literals_Comments") {
    auto error_of = [](String const& code, std::size_t i) -> String {
        Array<Token> t = tokens_of(code);
        REQUIRE(t.size() > i);
        REQUIRE(t[i].type() == tok_incorrect);
        return t[i].identifier();
    };

    REQUIRE(error_of("x = \"a\x80\"", 2) == "invalid utf-8 byte 0x80");
    REQUIRE(error_of("x = 'a\xff'", 2) == "invalid utf-8 byte 0xFF");
    REQUIRE(error_of("x = \"\"\"a\n\x80\"\"\"", 2) == "invalid utf-8 byte 0x80");
    // truncated sequence, overlong encoding, surrogate
    REQUIRE(error_of("x = \"\xe2\x82\"", 2) == "invalid utf-8 byte 0xE2");
    REQUIRE(error_of("x = \"\xc0\xaf\"", 2) == "invalid utf-8 byte 0xC0");
    REQUIRE(error_of("x = \"\xed\xa0\x80\"", 2) == "invalid utf-8 byte 0xED");
    // prefixed strings: the prefix is a token
    REQUIRE(error_of("x = r\"a\x80\"", 3) == "invalid utf-8 byte 0x80");
    REQUIRE(error_of("x = f\"a\x80{1}\"", 3) == "invalid utf-8 byte 0x80");
    REQUIRE(error_of("x = b'a\x80'", 3) == "invalid utf-8 byte 0x80");
    // valid utf-8 in a bytes literal is still not ASCII
    REQUIRE(error_of("x = b'a\xc3\xa9'", 3) == "bytes can only contain ASCII literal characters");

    REQUIRE(error_of("# \xff\nx = 1", 0) == "invalid utf-8 byte 0xFF");
    REQUIRE(error_of("x = 1  # ab\xc3\n", 3) == "invalid utf-8 byte 0xC3");

    // the invalid comment is printed back as written
    REQUIRE(tokens_of("# \xff\n")[0].source() == "# \xff");

    // valid utf-8 is accepted
    Array<Token> toks = tokens_of("x = \"\xc3\xa9\"  # \xe2\x82\xac\n");
    REQUIRE(toks[2].type() == tok_string);
    REQUIRE(toks[2].identifier() == "\xc3\xa9");
    REQUIRE(toks[3].type() == tok_comment);
}

// A 0xFF byte is not the end of the input (it reads as char(EOF))
// the parser reports `IndentationError`s from the indent tokens
TEST_CASE("Lexer_Indentation_Errors") {
    auto types = [](String code) {
        Array<int> out;
        for (Token const& tok: tokens_of(code)) {
            out.push_back(tok.type());
        }
        return out;
    };
    // unexpected indent: an indent token starts the second statement, its desindent follows
    REQUIRE(types("x = 1\n  y = 1\nz = 2\n") ==
            Array<int>{tok_identifier, tok_assign, tok_int, tok_newline, tok_indent,
                       tok_identifier, tok_assign, tok_int, tok_newline, tok_desindent,
                       tok_identifier, tok_assign, tok_int, tok_newline, tok_eof});
    // a block without indentation: no indent token after the `:`
    REQUIRE(types("if x:\npass\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_pass, tok_newline, tok_eof});

    // python's indentation stack: any width per block, a dedent closes blocks until one at
    // the same column
    REQUIRE(types("if x:\n  if y:\n     a\n  b\nc\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline,                  //
                       tok_indent, tok_if, tok_identifier, ':', tok_newline,      //
                       tok_indent, tok_identifier, tok_newline,                   //
                       tok_desindent, tok_identifier, tok_newline,                //
                       tok_desindent, tok_identifier, tok_newline, tok_eof});
    REQUIRE(types("if x:\n  if y:\n     a\nc\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline,                  //
                       tok_indent, tok_if, tok_identifier, ':', tok_newline,      //
                       tok_indent, tok_identifier, tok_newline,                   //
                       tok_desindent, tok_desindent, tok_identifier, tok_newline, tok_eof});
    // a block indented by 8 is one indent
    REQUIRE(types("if x:\n        a\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_eof});

    // blank lines, comment lines and continuation lines do not change the indentation
    REQUIRE(types("if x:\n  a\n\n      \n    # c\n # d\n  b = (1,\n2)\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline,                  //
                       tok_indent, tok_identifier, tok_newline,                   //
                       tok_newline, tok_newline,                                  //
                       tok_comment, tok_newline, tok_comment, tok_newline,        //
                       tok_identifier, tok_assign, '(', tok_int, ',', tok_int, ')',
                       tok_newline, tok_eof});

    // tabs move to the next multiple of 8: a tab and 8 spaces are the same column, but not
    // with tabs of 1 column (TabError)
    REQUIRE(types("if x:\n\ta\n\tb\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_identifier, tok_newline, tok_eof});
    REQUIRE(types("if x:\n\ta\n\t    b\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_indent, tok_identifier, tok_newline, tok_eof});

    auto error = [](String code) {
        for (Token const& tok: tokens_of(code)) {
            if (tok.type() == tok_incorrect) {
                return tok.identifier();
            }
        }
        return String();
    };
    String mismatch     = "unindent does not match any outer indentation level";
    String inconsistent = "inconsistent use of tabs and spaces in indentation";
    REQUIRE(error("if x:\n    a\n  b\n") == mismatch);
    REQUIRE(error("if x:\n  if y:\n     a\n   b\n") == mismatch);
    REQUIRE(error("if x:\n\ta\n        b\n") == inconsistent);
    REQUIRE(error("if x:\n        a\n\tb\n") == inconsistent);
    REQUIRE(error("if x:\n    a\n\tb\n") == inconsistent);
    REQUIRE(error("if x:\n    a\n    if y:\n\tb\n") == inconsistent);
    REQUIRE(error("if x:\n\tif y:\n\t\ta\n\t        b\n") == inconsistent);
    REQUIRE(lexer_error_kind(mismatch) == "IndentationError");
    REQUIRE(lexer_error_kind(inconsistent) == "TabError");

    // the line with the error does not change the indentation
    REQUIRE(types("if x:\n    a\n  b\n    c\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_incorrect, tok_identifier, tok_newline,
                       tok_identifier, tok_newline, tok_eof});

    // the unlexer prints 4 spaces per block
    REQUIRE(lex_it("if x:\n  if y:\n     a\n  b\n") == "if x:\n    if y:\n        a\n    b\n");
}

TEST_CASE("Lexer_FF_Byte_Is_Not_EOF") {
    String code = "x = 1\xff\nprint(x)\n";

    auto check = [](AbstractBuffer& reader) {
        Lexer        lex(reader);
        Array<Token> toks = lex.extract_token();

        bool incorrect = false;
        bool print     = false;
        for (Token const& tok: toks) {
            incorrect = incorrect || (tok.type() == tok_incorrect &&
                                      tok.identifier() == "invalid utf-8 byte 0xFF");
            print     = print || (tok.type() == tok_identifier && tok.identifier() == "print");
        }
        REQUIRE(incorrect);
        REQUIRE(print);
    };

    StringBuffer string_reader(code);
    check(string_reader);

    std::filesystem::path path = std::filesystem::temp_directory_path() / "lython_ff_byte.py";
    {
        std::ofstream out(path, std::ios::binary);
        out << code;
    }
    {
        FileBuffer file_reader(String(path.string().c_str()));
        check(file_reader);
    }
    std::filesystem::remove(path);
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
