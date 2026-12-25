
#include <catch2/catch_all.hpp>
#include <tuple>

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

// The tokens span their text: the keywords too, `is not` / `not in` end with their last word
// and `is` / `not` do not end after the token read ahead
TEST_CASE("Lexer_Token_Columns") {
    // (type, begin, end) of the tokens of the first line, the newline excluded
    auto columns = [](String code) {
        Array<std::tuple<int, int, int>> out;
        for (Token const& tok: tokens_of(code)) {
            if (tok.type() == tok_newline || tok.type() == tok_eof) {
                break;
            }
            out.push_back(std::make_tuple(int(tok.type()), tok.begin_col(), tok.end_col()));
        }
        return out;
    };
    using T = std::tuple<int, int, int>;
    auto ops = tokens_of("a is not b\n");
    int  op  = ops[1].type();

    REQUIRE(columns("if x:\n    pass\n") == Array<T>{T{tok_if, 0, 2}, T{tok_identifier, 3, 4}, T{':', 4, 5}});
    REQUIRE(columns("return None\n") == Array<T>{T{tok_return, 0, 6}, T{tok_none, 7, 11}});
    REQUIRE(columns("x = a is not None\n") == Array<T>{T{tok_identifier, 0, 1}, T{tok_assign, 2, 3},
                                                      T{tok_identifier, 4, 5}, T{op, 6, 12},
                                                      T{tok_none, 13, 17}});
    REQUIRE(columns("x = not a\n") ==
            Array<T>{T{tok_identifier, 0, 1}, T{tok_assign, 2, 3}, T{op, 4, 7}, T{tok_identifier, 8, 9}});
    REQUIRE(columns("a not in b\n") == Array<T>{T{tok_identifier, 0, 1}, T{op, 2, 8}, T{tok_identifier, 9, 10}});
    REQUIRE(columns("a is b\n") == Array<T>{T{tok_identifier, 0, 1}, T{op, 2, 4}, T{tok_identifier, 5, 6}});
    REQUIRE(columns("lambda: True\n") == Array<T>{T{tok_lambda, 0, 6}, T{':', 6, 7}, T{tok_true, 8, 12}});
    // `match` and `case` are soft keywords: the parser tells them from names
    REQUIRE(columns("match x:\n") == Array<T>{T{tok_identifier, 0, 5}, T{tok_identifier, 6, 7}, T{':', 7, 8}});
    REQUIRE(columns("case = 1\n") == Array<T>{T{tok_identifier, 0, 4}, T{tok_assign, 5, 6}, T{tok_int, 7, 8}});
}

// Explicit line joining: a backslash followed by a newline joins the two lines
TEST_CASE("Lexer_Line_Continuation") {
    auto types = [](String code) {
        Array<int> out;
        for (Token const& tok: tokens_of(code)) {
            out.push_back(tok.type());
        }
        return out;
    };
    Array<int> assign = types("x = 1 + 2\n");
    int        plus   = assign[3];

    // no newline token and the indentation of the next line does not matter
    REQUIRE(types("x = 1 + \\\n2\n") == assign);
    REQUIRE(types("x = 1 + \\\n        2\n") == assign);
    REQUIRE(types("x = 1 + \\\r\n2\n") == assign);
    REQUIRE(types("x = 1 \\\n\\\n+ 2\n") == assign);
    REQUIRE(types("if x:\n    y = 1 + \\\n2\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_assign, tok_int, plus, tok_int, tok_newline, tok_eof});
    // inside brackets too
    REQUIRE(types("x = (1 \\\n+ 2)\n") ==
            Array<int>{tok_identifier, tok_assign, '(', tok_int, plus, tok_int, ')', tok_newline,
                       tok_eof});
    // an empty line after the backslash ends the statement
    REQUIRE(types("x = 1 \\\n\ny\n") ==
            Array<int>{tok_identifier, tok_assign, tok_int, tok_newline, tok_identifier,
                       tok_newline, tok_eof});
    // in a comment the backslash does nothing
    REQUIRE(types("x = 1 # \\\ny\n") ==
            Array<int>{tok_identifier, tok_assign, tok_int, tok_comment, tok_newline,
                       tok_identifier, tok_newline, tok_eof});

    // a line with only white space and a backslash: its column is the indentation (python),
    // unless it is 0, then the next line counts
    REQUIRE(types("if x:\n    \\\n  a\n    b\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_identifier, tok_newline, tok_eof});
    REQUIRE(types("if x:\n\\\n    a\n    b\n") ==
            Array<int>{tok_if, tok_identifier, ':', tok_newline, tok_indent, tok_identifier,
                       tok_newline, tok_identifier, tok_newline, tok_eof});
    REQUIRE(types("x\n    \\\n\ny\n") ==
            Array<int>{tok_identifier, tok_newline, tok_newline, tok_identifier, tok_newline,
                       tok_eof});

    // strings: the backslash is an escape, `\` newline is removed from the value
    Array<Token> toks = tokens_of("'a\\\nb'\n");
    REQUIRE(toks[0].type() == tok_string);
    REQUIRE(toks[0].identifier() == "ab");

    // errors: the token is the `\`, the `^` goes under the character after it like python
    auto error = [](String code) -> Token {
        for (Token const& tok: tokens_of(code)) {
            if (tok.type() == tok_incorrect) {
                return tok;
            }
        }
        return Token(tok_eof, 0, 0);
    };
    String unexpected = "unexpected character after line continuation character";
    String eof        = "unexpected EOF while parsing";

    Token err = error("x = 1 \\ 2\n");
    REQUIRE(err.identifier() == unexpected);
    REQUIRE(err.line() == 1);
    REQUIRE(err.begin_col() == 7);
    REQUIRE(error("x = 1 + \\  \n2\n").identifier() == unexpected);
    REQUIRE(error("x = 1\n  \\ y\n").identifier() == unexpected);
    REQUIRE(lexer_error_kind(unexpected) == "SyntaxError");

    for (const char* code: {"x = 1 \\", "x = 1 \\\n", "x = 1 \\\r\n", "x = 1\n\\\n"}) {
        INFO(code);
        REQUIRE(error(code).identifier() == eof);
    }
    err = error("x = \\\n\\\n");
    REQUIRE(err.line() == 2);
    REQUIRE(err.begin_col() == 1);
    REQUIRE(lexer_error_kind(eof) == "SyntaxError");

    // the joined lines are printed back as one line
    REQUIRE(lex_it("x = 1 + \\\n    2\n") == "x = 1 + 2\n");
    REQUIRE(lex_it("if x:\n  y = (1 \\\n+ 2)\n") == "if x:\n    y = (1 + 2)\n");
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

// Inside brackets a comment is dropped like the newline after it (python), the lexer keeps it
// aside for the parser (bracket_comments)
TEST_CASE("Lexer_Comment_In_Brackets") {
    {
        StringBuffer reader(String("f(a,  # why\n  # own\n  b)  # stmt\n"));
        Lexer        lex(reader);
        lex.extract_token();
        REQUIRE(lex.bracket_comments.size() == 2);
        CHECK(lex.bracket_comments[0].text == " why");
        CHECK(lex.bracket_comments[0].line == 1);
        CHECK(!lex.bracket_comments[0].own_line);
        CHECK(lex.bracket_comments[1].text == " own");
        CHECK(lex.bracket_comments[1].line == 2);
        CHECK(lex.bracket_comments[1].own_line);
    }

    auto types = [](String code) {
        Array<int> out;
        for (Token const& tok: tokens_of(code)) {
            out.push_back(tok.type());
        }
        return out;
    };
    REQUIRE(types("print(1 # c\n)\n") == types("print(1)\n"));
    REQUIRE(types("[1, # a\n 2]\n") == types("[1, 2]\n"));
    REQUIRE(types("{  # a\n    # b\n    1: 2,  # c\n}\n") == types("{1: 2,}\n"));
    REQUIRE(types("def f(a,  # a\n      b):  # c\n    pass\n") ==
            types("def f(a, b):  # c\n    pass\n"));
    REQUIRE(types("x[  # a\n0]\n") == types("x[0]\n"));
    REQUIRE(types("from m import (  # a\n    b,  # b\n)\n") == types("from m import (b,)\n"));
    // after the closing bracket the comment is kept
    REQUIRE(types("x = (1  # a\n)  # b\n") ==
            Array<int>{tok_identifier, tok_assign, '(', tok_int, ')', tok_comment, tok_newline,
                       tok_eof});
    // a `#` in a string is not a comment
    REQUIRE(types("f('#',  # a\n  2)\n") == types("f('#', 2)\n"));
}
