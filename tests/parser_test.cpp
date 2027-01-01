// #include "cases.h"
#include "cases_sample.h"

#include <catch2/catch_all.hpp>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

// Kiwi
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "parser/format_spec.h"
#include "utilities/strings.cpp"

//
#include "libtest.h"

using namespace lython;


TEST_CASE("FormatSpecifier") {
    #define COMPARE_FMT(x) {\
        auto result = FormatSpecifier::parse(x);\
        REQUIRE(result.valid == true);\
        REQUIRE((result.__str__()) == String(x));\
    }

    // Valid Format specifiers
    COMPARE_FMT("");
    COMPARE_FMT("c=+#040.2f");
    COMPARE_FMT("10d");
    COMPARE_FMT(">25");
    COMPARE_FMT("<25");
    COMPARE_FMT("10.2f");
    COMPARE_FMT("010.2f");
    COMPARE_FMT(">10,d");
    COMPARE_FMT("_x");
    COMPARE_FMT("z.1f");
    COMPARE_FMT("^10s");
    COMPARE_FMT("*<+#08_.3e");
    COMPARE_FMT(".0%");
    COMPARE_FMT("0");

    {
        auto spec = FormatSpecifier::parse("*<+#08_.3e");
        REQUIRE(spec.fill == '*');
        REQUIRE(spec.align == '<');
        REQUIRE(spec.sign == '+');
        REQUIRE(spec.alternate == '#');
        REQUIRE(spec.pad == '0');
        REQUIRE(spec.width == 8);
        REQUIRE(spec.grouping == '_');
        REQUIRE(spec.has_precision);
        REQUIRE(spec.precision == 3);
        REQUIRE(spec.type == 'e');
        REQUIRE(!FormatSpecifier::parse("10").has_precision);
        REQUIRE(FormatSpecifier::parse(".0f").has_precision);
    }


    #define COMPARE_INVALID(x) {\
        auto result = FormatSpecifier::parse(x);\
        REQUIRE(result.valid == false);\
    }

    // 
    COMPARE_INVALID("efewefwef");
    COMPARE_INVALID("cc=+#040.2f");
    COMPARE_INVALID("c=+#d40.2f");
    COMPARE_INVALID("abc");
    COMPARE_INVALID(".f");
    COMPARE_INVALID("10.2fx");
}


inline String parse_it(String code) 
{
    StringBuffer reader(code);
    Lexer  lex(reader);
    Parser parser(lex);

    auto mod = Unique<Module>(parser.parse_module());
    lyassert(mod->body.size() > 0, "Should parse more than one expression");

    std::cout << std::string(80, '-') << '\n';
    std::cout << "Parsing Diag\n";
    std::cout << std::string(80, '-') << '\n';
    parser.show_diagnostics(std::cout);
    std::cout << std::string(80, '-') << '\n';

    auto data = str(mod.get());
    return data;
}

#define TEST_PARSING(code) \
    SECTION(#code) { REQUIRE(strip(parse_it(code())) == strip(code())); }

TEST_CASE("Parser") {
    CODE_SAMPLES(TEST_PARSING);
    IMPORT_TEST(TEST_PARSING);
}

bool   reparse(String const& code, String& printed);
String drop_blank_lines(String const& code);

bool parse_fails(String const& code) {
    String printed;
    return !reparse(code, printed);
}

TEST_CASE("Parser_ImplicitConcat") {
    String printed;
    REQUIRE(reparse("a = (\"a\"\n     'b')", printed));
    REQUIRE(strip(printed) == "a = \"a\" 'b'");

    // bytes and str cannot be mixed
    REQUIRE(parse_fails("a = b\"a\" \"b\""));
    REQUIRE(parse_fails("a = \"a\" b\"b\""));
    REQUIRE(parse_fails("a = f\"{a}\" b\"b\""));

    // f-strings are not patterns
    REQUIRE(parse_fails("match a:\n    case \"a\" f\"b\":\n        pass\n"));
}

// A node given as a Node* is kept as the member of its family only (an expression is not also
// recorded as a pattern and a statement: UBSan downcast errors, the wrong error location)
TEST_CASE("Parser_ErrorNodeFamily") {
    StringBuffer reader(String("x = 1\n"));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());
    Assign* assign = cast<Assign>(mod.body[0]);
    REQUIRE(assign != nullptr);

    ParsingError expr_err;
    add_wip_expr(expr_err, (Node*)assign->value);
    REQUIRE(expr_err.expr == assign->value);
    REQUIRE(expr_err.pat == nullptr);
    REQUIRE(expr_err.stmt == nullptr);

    ParsingError stmt_err(Array<int>(), dummy(), (Node*)assign, LOC);
    REQUIRE(stmt_err.stmt == assign);
    REQUIRE(stmt_err.expr == nullptr);
    REQUIRE(stmt_err.pat == nullptr);
}

// Any string literal starting a body is its docstring (not bytes, not f-strings)
TEST_CASE("Parser_Docstring") {
    auto check = [](String const& code, bool is_doc, String const& value, std::size_t body) {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        REQUIRE(mod.body.size() == 1);

        Optional<Docstring>* doc   = nullptr;
        Array<StmtNode*>*    stmts = nullptr;
        if (FunctionDef* fun = cast<FunctionDef>(mod.body[0])) {
            doc   = &fun->docstring;
            stmts = &fun->body;
        } else if (ClassDef* cls = cast<ClassDef>(mod.body[0])) {
            doc   = &cls->docstring;
            stmts = &cls->body;
        }
        REQUIRE(doc != nullptr);
        REQUIRE(doc->has_value() == is_doc);
        if (is_doc) {
            REQUIRE(doc->value().docstring == value);
        }
        REQUIRE(stmts->size() == body);

        // printed back as written
        REQUIRE(strip(str(&mod)) == strip(code));
    };

    check("def f():\n    \"\"\"doc\"\"\"\n", true, "doc", 0);
    check("def f():\n    r\"\"\"a\\d\"\"\"\n    return 1\n", true, "a\\d", 1);
    check("def f():\n    'single'\n    return 1\n", true, "single", 1);
    check("def f():\n    \"a\" \"b\"\n    return 1\n", true, "ab", 1);
    check("def f():\n    b\"x\"\n    return 1\n", false, "", 2);
    check("def f():\n    f\"x\"\n    return 1\n", false, "", 2);
    check("class A:\n    \"\"\"doc\"\"\"\n", true, "doc", 0);
    check("class A:\n    R'doc'\n    x = 1\n", true, "doc", 1);
}

// Number of utf8 characters in `text`
static std::size_t utf8_length(String const& text) {
    std::size_t n = 0;
    for (char c: text) {
        n += (c & 0xC0) != 0x80;
    }
    return n;
}

// The `^` are under the character that caused the error, non ASCII text before it
// takes one column per character, not per byte
TEST_CASE("Parser_ErrorUnderline_Utf8") {
    auto caret_under = [](String const& code) -> String {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        try {
            parser.parse_to_module(&mod);
        } catch (SyntaxError const&) {}
        REQUIRE(parser.has_errors());

        StringStream ss;
        parser.show_diagnostics(ss);
        Array<String> lines = split('\n', ss.str());

        // |<code>
        // |    ^
        for (std::size_t i = 0; i + 1 < lines.size(); i++) {
            std::size_t bar  = lines[i].find('|');
            std::size_t mark = lines[i + 1].find('^');
            if (bar == String::npos || mark == String::npos || lines[i + 1].find('|') != bar) {
                continue;
            }
            String      text   = lines[i].substr(bar + 1);
            std::size_t column = mark - bar - 1;

            // the character at `column`
            std::size_t n = 0;
            for (std::size_t b = 0; b < text.size(); b++) {
                if ((text[b] & 0xC0) == 0x80) {
                    continue;
                }
                if (n == column) {
                    std::size_t e = b + 1;
                    while (e < text.size() && (text[e] & 0xC0) == 0x80) {
                        e += 1;
                    }
                    return text.substr(b, e - b);
                }
                n += 1;
            }
            return "<end:" + String(std::to_string(column).c_str()) + "/" +
                   String(std::to_string(utf8_length(text)).c_str()) + ">";
        }
        return "<no underline>";
    };

    REQUIRE(caret_under("x = (\"a\", 1 2)\n") == "2");
    REQUIRE(caret_under("x = (\"\xc3\xa9\", 1 2)\n") == "2");
    REQUIRE(caret_under("x = (\"\xc3\xa9\xc3\xa9\xe2\x82\xac\", 1 2)\n") == "2");
}

// async def / async for / async with / async comprehensions
TEST_CASE("Parser_Async") {
    String code = "async def f():\n"
                  "    await g()\n"
                  "    for i in x:\n"
                  "        pass\n"
                  "    async for i in x:\n"
                  "        pass\n"
                  "    with c:\n"
                  "        pass\n"
                  "    async with c as d:\n"
                  "        pass\n"
                  "    return [i async for i in y if i], {i: 1 async for i in y}, (i async for i in y)\n"
                  "\n"
                  "\n"
                  "def h():\n"
                  "    return [i for i in y]\n";

    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());
    REQUIRE(strip(str(&mod)) == strip(code));

    FunctionDef* f = cast<FunctionDef>(mod.body[0]);
    REQUIRE(f != nullptr);
    REQUIRE(f->async);
    REQUIRE(!cast<For>(f->body[1])->async);
    REQUIRE(cast<For>(f->body[2])->async);
    REQUIRE(!cast<With>(f->body[3])->async);
    REQUIRE(cast<With>(f->body[4])->async);
    REQUIRE(!cast<FunctionDef>(mod.body[1])->async);
}

// Two blank lines after a class or a function, whatever their last statement is
TEST_CASE("Parser_BlankLines_After_Class") {
    String code = "class A:\n    x = 1\ndef h():\n    return 1\nclass B:\n    def m(self):\n"
                  "        pass\nclass C:\n    pass\nx = 1\n";
    String expected = "class A:\n    x = 1\n\n\ndef h():\n    return 1\n\n\nclass B:\n"
                      "    def m(self):\n        pass\n\n\nclass C:\n    pass\n\n\nx = 1";
    REQUIRE(strip(parse_it(code)) == expected);
}

// PEP 8: two blank lines around the top level definitions, one around the methods and the
// nested functions, the comments before a definition stay with it, no blank line at the
// start of a block
TEST_CASE("Parser_BlankLines_PEP8") {
    String code = "import os\n"
                  "x = 1\n"
                  "def f():\n"
                  "    pass\n"
                  "class A:\n"
                  "    \"\"\"doc\"\"\"\n"
                  "    def m(self):\n"
                  "        pass\n"
                  "\n\n\n"
                  "    # before n\n"
                  "    # second line\n"
                  "    def n(self):\n"
                  "        y = 1\n"
                  "        def inner():\n"
                  "            pass\n"
                  "        return inner\n"
                  "    z = 2\n"
                  "    w = 3\n"
                  "@deco\n"
                  "def g():\n"
                  "    \"\"\"doc\"\"\"\n"
                  "    def h():\n"
                  "        pass\n"
                  "# before k\n"
                  "class K:\n"
                  "    class Inner:\n"
                  "        pass\n"
                  "if x:\n"
                  "    def k():\n"
                  "        pass\n"
                  "    k()\n";
    String expected = "import os\n"
                      "x = 1\n"
                      "\n\n"
                      "def f():\n"
                      "    pass\n"
                      "\n\n"
                      "class A:\n"
                      "    \"\"\"doc\"\"\"\n"
                      "\n"
                      "    def m(self):\n"
                      "        pass\n"
                      "\n"
                      "    # before n\n"
                      "    # second line\n"
                      "    def n(self):\n"
                      "        y = 1\n"
                      "\n"
                      "        def inner():\n"
                      "            pass\n"
                      "\n"
                      "        return inner\n"
                      "\n"
                      "    z = 2\n"
                      "    w = 3\n"
                      "\n\n"
                      "@deco\n"
                      "def g():\n"
                      "    \"\"\"doc\"\"\"\n"
                      "\n"
                      "    def h():\n"
                      "        pass\n"
                      "\n\n"
                      "# before k\n"
                      "class K:\n"
                      "    class Inner:\n"
                      "        pass\n"
                      "\n\n"
                      "if x:\n"
                      "    def k():\n"
                      "        pass\n"
                      "\n"
                      "    k()";
    String printed;
    REQUIRE(reparse(code, printed));
    CHECK(strip(printed) == expected);

    // printing is stable
    String reprinted;
    REQUIRE(reparse(printed, reprinted));
    CHECK(reprinted == printed);
}

// A class body accepts any statement, expression statements included
TEST_CASE("Parser_ClassBody_Statements") {
    String code = "class C:\n"
                  "    \"doc\"\n"
                  "    print(1)\n"
                  "    a = 1\n"
                  "    a\n"
                  "    if a:\n        b = 2\n"
                  "    for i in range(2):\n        print(i)\n"
                  "    while a < 3:\n        a += 1\n"
                  "    try:\n        pass\n    except E:\n        pass\n"
                  "    with c as d:\n        pass\n"
                  "    del a\n"
                  "    import math\n"
                  "    assert b\n"
                  "x = 2\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());
    REQUIRE(mod.body.size() == 2);
    ClassDef* cls = cast<ClassDef>(mod.body[0]);
    REQUIRE(cls != nullptr);
    REQUIRE(cls->docstring.has_value());
    REQUIRE(cls->body.size() == 11);
    REQUIRE(cls->body[0]->kind == NodeKind::Expr);
    REQUIRE(cls->body[2]->kind == NodeKind::Expr);
    REQUIRE(mod.body[1]->kind == NodeKind::Assign);

    String printed;
    REQUIRE(reparse("class C:\n    print(1)\nx = 2\n", printed));
    REQUIRE(strip(printed) == "class C:\n    print(1)\n\n\nx = 2");
    REQUIRE(reparse("class C: print(1); y = 1\n", printed));
    REQUIRE(strip(printed) == "class C:\n    print(1)\n    y = 1");
}

// Sequence patterns are printed with the brackets they were written with
TEST_CASE("Parser_MatchSequence_Brackets") {
    String code = "match x:\n"
                  "    case [a, b]:\n        pass\n"
                  "    case (a, b):\n        pass\n"
                  "    case a, *b:\n        pass\n"
                  "    case (a,):\n        pass\n"
                  "    case ():\n        pass\n"
                  "    case [(a, b), [c]]:\n        pass";
    REQUIRE(strip(parse_it(code)) == code);
}

// Parsing errors print the source line (not the tokens printed back) and the received token
TEST_CASE("Parser_Error_SourceLine") {
    auto diagnostics = [](String const& code) -> String {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        try {
            parser.parse_to_module(&mod);
        } catch (SyntaxError const&) {}
        StringStream ss;
        parser.show_diagnostics(ss);
        return ss.str();
    };

    String out = diagnostics("x = a  +  )\nprint(1)\n");
    INFO(out);
    REQUIRE(out.find("|x = a  +  )\n") != String::npos);
    REQUIRE(out.find("|          ^") != String::npos);

    // the statement ended too early: its source line, `^` after the last character
    out = diagnostics("x = \"a\" if\ny = 1\n");
    INFO(out);
    REQUIRE(out.find("|x = \"a\" if\n") != String::npos);
    REQUIRE(out.find("|          ^") != String::npos);

    // the lexer explains what is wrong: python's message for the invalid characters
    out = diagnostics("\xe2\x82\xac = 1\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid character '\xe2\x82\xac' (U+20AC)") != String::npos);

    // an invalid token starting a statement: the `^` is under the token (python's placement)
    REQUIRE(out.find("|\xe2\x82\xac = 1\n") != String::npos);
    REQUIRE(out.find("|^\n") != String::npos);

    out = diagnostics("'a\\xZZ' + 1\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: truncated \\xXX escape") != String::npos);
    REQUIRE(out.find("|'a\\xZZ' + 1\n") != String::npos);
    REQUIRE(out.find("|^^^^^^^\n") != String::npos);

    out = diagnostics("def f():\n    \xe2\x82\xac = 1\n");
    INFO(out);
    REQUIRE(out.find("|    \xe2\x82\xac = 1\n") != String::npos);
    REQUIRE(out.find("|    ^\n") != String::npos);

    out = diagnostics("def f():\n    return 1\xe2\x82\xac\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid character '\xe2\x82\xac' (U+20AC)") != String::npos);

    // 0xFF is not the end of the file
    out = diagnostics("x = 1\xff\nprint(x)\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid utf-8 byte 0xFF") != String::npos);

    // the whole file must be valid utf-8, string literals and comments included
    out = diagnostics("x = \"a\x80\"\nprint(x)\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid utf-8 byte 0x80") != String::npos);

    out = diagnostics("x = f\"a\x80{1}\"\nprint(x)\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid utf-8 byte 0x80") != String::npos);

    out = diagnostics("x = 1  # \xff\nprint(x)\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid utf-8 byte 0xFF") != String::npos);

    out = diagnostics("def f():\n    # \xc3\n    return 1\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: invalid utf-8 byte 0xC3") != String::npos);

    out = diagnostics("x = [1,\n     2 3]\n");
    INFO(out);
    REQUIRE(out.find("|     2 3]") != String::npos);
    REQUIRE(out.find("but got int") != String::npos);

    // python's IndentationError messages
    out = diagnostics("x = 1\n  y = 1\n");
    INFO(out);
    REQUIRE(out.find("IndentationError: unexpected indent") != String::npos);
    REQUIRE(out.find("|  y = 1\n") != String::npos);
    // python3.12 prints no `^` for an unexpected indent
    REQUIRE(out.find("^") == String::npos);

    // the block keeps going after the unexpected indent: one error, `return` is in the function
    out = diagnostics("def f():\n    x = 1\n            y = 2\n    return 1\nz = 1 +\n");
    INFO(out);
    REQUIRE(out.find("Parsing error messages (2)") != String::npos);
    REQUIRE(out.find("|            y = 2\n") != String::npos);
    REQUIRE(out.find("|            ^") == String::npos);
    REQUIRE(out.find("|z = 1 +\n") != String::npos);

    // a dedent must go back to the column of an outer block
    out = diagnostics("if x:\n    a = 1\n  b = 2\nc = 1 +\n");
    INFO(out);
    REQUIRE(out.find("IndentationError: unindent does not match any outer indentation level") !=
            String::npos);
    REQUIRE(out.find("|  b = 2\n") != String::npos);
    // python3.12: the `^` is after the line
    REQUIRE(out.find("|  b = 2\n    |       ^\n") != String::npos);
    // the line is skipped, parsing goes on
    REQUIRE(out.find("Parsing error messages (2)") != String::npos);
    REQUIRE(out.find("|c = 1 +\n") != String::npos);

    // tabs and spaces that compare differently with tabs of 8 and 1 columns
    for (const char* code: {
             "if x:\n\ta = 1\n        b = 2\n",
             "if x:\n        a = 1\n\tb = 2\n",
             "if x:\n    a = 1\n\tb = 2\n",
             "if x:\n    a = 1\n    if x:\n\tb = 2\n",
         }) {
        out = diagnostics(code);
        INFO(code);
        INFO(out);
        REQUIRE(out.find("TabError: inconsistent use of tabs and spaces in indentation") !=
                String::npos);
        REQUIRE(out.find("Parsing error messages (1)") != String::npos);
        // python3.12 prints no `^` for a TabError
        REQUIRE(out.find("^") == String::npos);
    }

    // a line indented with tabs: the `^` line has the same tabs (the terminal expands both
    // lines the same way)
    out = diagnostics("if 1:\n\tx = = 2\n");
    INFO(out);
    REQUIRE(out.find("|\tx = = 2\n    |\t    ^\n") != String::npos);
    out = diagnostics("x = (1,\t\t2 3)\n");
    INFO(out);
    REQUIRE(out.find("|x = (1,\t\t2 3)\n    |       \t\t  ^\n") != String::npos);

    // a missing block: one `^` under the first character of the statement (python3.12)
    out = diagnostics("if x:\npass\n");
    INFO(out);
    REQUIRE(out.find("IndentationError: expected an indented block") != String::npos);
    REQUIRE(out.find("|pass\n    |^\n") != String::npos);

    // a backslash not followed by a newline, the `^` after the backslash like python
    out = diagnostics("x = 1 \\ 2\ny = 1 +\n");
    INFO(out);
    REQUIRE(out.find("SyntaxError: unexpected character after line continuation character") !=
            String::npos);
    REQUIRE(out.find("|x = 1 \\ 2\n") != String::npos);
    REQUIRE(out.find("|       ^\n") != String::npos);
    REQUIRE(out.find("Parsing error messages (2)") != String::npos);

    for (const char* code: {"x = 1 + \\", "x = 1 + \\\n"}) {
        out = diagnostics(code);
        INFO(code);
        INFO(out);
        REQUIRE(out.find("SyntaxError: unexpected EOF while parsing") != String::npos);
        REQUIRE(out.find("|x = 1 + \\\n") != String::npos);
        REQUIRE(out.find("|         ^\n") != String::npos);
        REQUIRE(out.find("Parsing error messages (1)") != String::npos);
    }

    // joined lines are one logical line: no unexpected indent
    out = diagnostics("x = 1 + \\\n        2\ny = 1 +\n");
    INFO(out);
    REQUIRE(out.find("Parsing error messages (1)") != String::npos);
    REQUIRE(out.find("|y = 1 +\n") != String::npos);

    // a comment line before the first statement of a block
    out = diagnostics("def f():\n  # c\n        # d\n\n  return 1\nx = 1 +\n");
    INFO(out);
    REQUIRE(out.find("Parsing error messages (1)") != String::npos);
    REQUIRE(out.find("|x = 1 +\n") != String::npos);

    struct Block {
        const char* code;
        const char* message;
    };
    for (Block const& block: {
             Block{"if x:\npass\n", "after 'if' statement on line 1"},
             Block{"if x:\n", "after 'if' statement on line 1"},
             Block{"if x:\n    pass\nelif y:\nx\n", "after 'elif' statement on line 3"},
             Block{"if x:\n    pass\nelse:\nx\n", "after 'else' statement on line 3"},
             Block{"def f():\nreturn 1\n", "after function definition on line 1"},
             Block{"async def f():\nreturn 1\n", "after function definition on line 1"},
             Block{"class A:\nx = 1\n", "after class definition on line 1"},
             Block{"for i in x:\nx\n", "after 'for' statement on line 1"},
             Block{"for i in x:\n    x\nelse:\nx\n", "after 'else' statement on line 3"},
             Block{"while x:\nx\n", "after 'while' statement on line 1"},
             Block{"while x:\n    x\nelse:\nx\n", "after 'else' statement on line 3"},
             Block{"with x:\nx\n", "after 'with' statement on line 1"},
             Block{"try:\nx\n", "after 'try' statement on line 1"},
             Block{"try:\n    x\nexcept E:\nx\n", "after 'except' statement on line 3"},
             Block{"try:\n    x\nexcept E:\n    x\nelse:\nx\n",
                   "after 'else' statement on line 5"},
             Block{"try:\n    x\nfinally:\nx\n", "after 'finally' statement on line 3"},
             Block{"match x:\ncase 1:\n    pass\n", "after 'match' statement on line 1"},
             Block{"match x:\n    case 1:\n    pass\n", "after 'case' statement on line 2"},
         }) {
        out = diagnostics(block.code);
        INFO(block.code);
        INFO(out);
        REQUIRE(out.find(String("IndentationError: expected an indented block ") + block.message) !=
                String::npos);
    }
}

// Every compound statement accepts simple statements on the same line as its `:`,
// they are printed back as an indented block
TEST_CASE("Parser_InlineBody") {
    auto check = [](String const& code, String const& expected) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        REQUIRE(strip(printed) == strip(expected));
    };

    check("def f(): return 3\n", "def f():\n    return 3\n");
    check("def f(x): y = x; return y\n", "def f(x):\n    y = x\n    return y\n");
    check("def f(): pass;\n", "def f():\n    pass\n");
    check("def f(): return 3", "def f():\n    return 3\n");
    check("def f(): return 3  # c\n", "def f():\n    return 3  # c\n");
    check("async def f(): return 3\n", "async def f():\n    return 3\n");
    check("class A: pass\n", "class A:\n    pass\n");
    check("class A(B): x = 1; y = 2\n", "class A(B):\n    x = 1\n    y = 2\n");
    check("if a: b = 1\nelif c: b = 2\nelse: b = 3\n",
          "if a:\n    b = 1\nelif c:\n    b = 2\nelse:\n    b = 3\n");
    check("for i in x: pass\nelse: pass\n", "for i in x:\n    pass\nelse:\n    pass\n");
    check("while x: pass\nelse: pass\n", "while x:\n    pass\nelse:\n    pass\n");
    check("with a as b: pass\n", "with a as b:\n    pass\n");
    check("try: pass\nexcept E: pass\nelse: pass\nfinally: pass\n",
          "try:\n    pass\nexcept E:\n    pass\nelse:\n    pass\nfinally:\n    pass\n");
    check("match x:\n    case 1: pass\n    case _: y = 1; z = 2\n",
          "match x:\n    case 1:\n        pass\n    case _:\n        y = 1\n        z = 2\n");
    // mixed with blocks, the following statement is not in the body
    check("def f():\n    if a: return 1\n    return 2\nx = 1\n",
          "def f():\n    if a:\n        return 1\n    return 2\n\n\nx = 1\n");

    // the body is a list of statements (not an Inline node), the docstring is extracted
    {
        StringBuffer reader(String("def f(): \"doc\"; x = 1; return x\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        FunctionDef* fun = cast<FunctionDef>(mod.body[0]);
        REQUIRE(fun->docstring.has_value());
        REQUIRE(fun->body.size() == 2);
    }

    // `;` separated statements in an indented block are a list of statements too
    check("def f():\n    \"doc\"; return 1\n", "def f():\n    \"doc\"\n    return 1\n");
    check("def f():\n    x = 1; return x  # c\n", "def f():\n    x = 1\n    return x  # c\n");
    check("a = 1; b = 2\nc = 3\n", "a = 1\nb = 2\nc = 3\n");
    {
        StringBuffer reader(String("def f():\n    \"doc\"; x = 1; return x\n"
                                   "class A:\n    'cdoc'; y = 1\n"
                                   "a = 1; b = 2\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        REQUIRE(mod.body.size() == 4);
        FunctionDef* fun = cast<FunctionDef>(mod.body[0]);
        REQUIRE(fun != nullptr);
        REQUIRE(fun->docstring.has_value());
        REQUIRE(fun->docstring.value().docstring == "doc");
        REQUIRE(fun->body.size() == 2);
        ClassDef* cls = cast<ClassDef>(mod.body[1]);
        REQUIRE(cls != nullptr);
        REQUIRE(cls->docstring.has_value());
        REQUIRE(cls->body.size() == 1);
        REQUIRE(mod.body[2]->kind == NodeKind::Assign);
        REQUIRE(mod.body[3]->kind == NodeKind::Assign);
    }

    // every simple statement can be followed by a `;`
    check("import math; x = 1\n", "import math\nx = 1\n");
    check("import math as m, os; x = 1\n", "import math as m, os\nx = 1\n");
    check("from math import pi; x = 1\n", "from math import pi\nx = 1\n");
    check("from math import (pi, e); x = 1\n", "from math import pi, e\nx = 1\n");
    check("from .a import b as c; x = 1\n", "from .a import b as c\nx = 1\n");
    check("import math;\n", "import math\n");
    check("x = 1; import math\n", "x = 1\nimport math\n");
    check("del a; x = 1\n", "del a\nx = 1\n");
    check("del a, b[0],; x = 1\n", "del a, b[0]\nx = 1\n");
    check("def f():\n    return; x = 1\n", "def f():\n    return\n    x = 1\n");
    check("def f():\n    yield; x = 1\n", "def f():\n    yield\n    x = 1\n");
    check("def f():\n    x = yield; y = 1\n", "def f():\n    x = yield\n    y = 1\n");
    REQUIRE(!parse_fails("def f():\n    f((yield)); x = [(yield)]\n"));
    check("raise; x = 1\n", "raise\nx = 1\n");
    check("if a: import math; del b; raise\n",
          "if a:\n    import math\n    del b\n    raise\n");
    {
        // `del a; f()` the call is not a target of the del
        StringBuffer reader(String("del a; f()\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        REQUIRE(mod.body.size() == 2);
        Delete* del = cast<Delete>(mod.body[0]);
        REQUIRE(del != nullptr);
        REQUIRE(del->targets.size() == 1);
        REQUIRE(mod.body[1]->kind == NodeKind::Expr);
    }
    REQUIRE(parse_fails("import; x = 1\n"));
    REQUIRE(parse_fails("import math;; x = 1\n"));
    REQUIRE(parse_fails("x = 1; if x: pass\n"));
    REQUIRE(parse_fails("x = 1; def f(): pass\n"));

    // compound statements cannot be on the same line
    REQUIRE(parse_fails("if a: if b: pass\n"));
    REQUIRE(parse_fails("class A: def f(self): pass\n"));
    REQUIRE(parse_fails("while a: for i in x: pass\n"));
    // the body is either on the same line or an indented block
    REQUIRE(parse_fails("def f(): pass\n    return 1\n"));
    REQUIRE(parse_fails("match x: case 1: pass\n"));

    // a bare statement ending an inline body leaves its newline: the dedent can follow
    check("try:\n    try: f()\n    except E: raise\nexcept F: pass\n",
          "try:\n    try:\n        f()\n    except E:\n        raise\nexcept F:\n    pass\n");
    check("def f():\n    if a: return\nx = 1\n", "def f():\n    if a:\n        return\n\n\nx = 1\n");
    check("def f():\n    if a: yield\nx = 1\n", "def f():\n    if a:\n        yield\n\n\nx = 1\n");
    check("def f():\n    if a: x = yield\nx = 1\n",
          "def f():\n    if a:\n        x = yield\n\n\nx = 1\n");
    check("def f():\n    if a: return  # c\nx = 1\n",
          "def f():\n    if a:\n        return  # c\n\n\nx = 1\n");
    check("for i in x:\n    if a: pass\ny = 1\n", "for i in x:\n    if a:\n        pass\ny = 1\n");
    check("for i in x:\n    if a: break\ny = 1\n", "for i in x:\n    if a:\n        break\ny = 1\n");
    check("for i in x:\n    if a: continue\ny = 1\n",
          "for i in x:\n    if a:\n        continue\ny = 1\n");
    check("if a:\n    if b: raise\n", "if a:\n    if b:\n        raise\n");
}

// `match` and `case` are soft keywords: `match` starts a match statement only when it is
// followed by a subject and a `:` ending the line, they are names everywhere else
TEST_CASE("Parser_SoftKeywords") {
    auto check = [](String const& code, String const& expected) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        REQUIRE(strip(printed) == strip(expected));
    };
    auto first_kind = [](String const& code) {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        INFO(code);
        REQUIRE(!parser.has_errors());
        REQUIRE(!mod.body.empty());
        return mod.body[0]->kind;
    };

    for (char const* code: {"match = 1\n",
                            "match += 1\n",
                            "match, rest = f()\n",
                            "match: int = 1\n",
                            "match[0]: int = 1\n",
                            "match(x): int\n",
                            "match.group()\n",
                            "match(x)\n",
                            "match[x]\n",
                            "match - x\n",
                            "match * x\n",
                            "match(lambda y: 1)\n",
                            "match = lambda y: 1\n",
                            "match(f\"{x}\")\n",
                            "match(f\"{x}\", f\"{y:>{w}}\")\n",
                            "match[f\"{x}\"]\n",
                            "match(f\"{x}:\")\n",
                            "match(f\"\"\"{x}\n:\"\"\")\n",
                            "match(f\"{x}\") + f\"{y}\"\n",
                            "match(f'{x[\"a\"]}')\n",
                            "case = 1\n",
                            "case(x)\n",
                            "type = 1\n",
                            "_ = 1\n"}) {
        CHECK(first_kind(code) != NodeKind::Match);
        String printed;
        INFO(code);
        CHECK(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    }

    for (char const* code: {"match x:\n    case 1: pass\n",
                            "match (x):\n    case 1: pass\n",
                            "match [x]:\n    case 1: pass\n",
                            "match -x:\n    case 1: pass\n",
                            "match *x, y:\n    case 1: pass\n",
                            "match x, y:\n    case 1: pass\n",
                            "match x:  # c\n    case 1: pass\n",
                            "match (lambda: 1)():\n    case 1: pass\n",
                            "match {1: 2}:\n    case 1: pass\n",
                            "match x[1:2]:\n    case 1: pass\n",
                            "match f\"{x}\":\n    case 1: pass\n",
                            "match (f\"{x}\"):\n    case 1: pass\n",
                            "match [f\"{x}\"]:\n    case 1: pass\n",
                            "match (f\"{x}\", f\"{y:>{w}}\"):\n    case 1: pass\n",
                            "match (f\"{x}\"\n       f\"{y}\"):\n    case 1: pass\n",
                            "match (f\"\"\"{x}\n:\"\"\"):\n    case 1: pass\n",
                            "match (f'{x[\"a\"]}'):\n    case 1: pass\n",
                            "match (rb\"x\", u\"y\"):\n    case 1: pass\n",
                            "match match:\n    case case: pass\n",
                            "match x:\n    case [match, case, *_]: pass\n"}) {
        CHECK(first_kind(code) == NodeKind::Match);
    }

    check("print(match, case, type, _)\n", "print(match, case, type, _)\n");
    check("def match(match, case=1): return match.case\n",
          "def match(match, case=1):\n    return match.case\n");
    check("f(match=1, case=2)\n", "f(match=1, case=2)\n");
    check("class match: case = 1\n", "class match:\n    case = 1\n");
    check("import match as case\n", "import match as case\n");
    check("match x, y:\n    case (1, 2): pass\n", "match (x, y):\n    case (1, 2):\n        pass\n");
    check("match match:\n    case case: pass\n", "match match:\n    case case:\n        pass\n");
    // the f-string read ahead is read again by the parser
    check("match (f\"{x!r:>{w}}\"):\n    case 1: pass\n",
          "match f\"{x!r:>{w}}\":\n    case 1:\n        pass\n");
    check("match [f\"{x}\"]:\n    case [1]: pass\n", "match [f\"{x}\"]:\n    case [1]:\n        pass\n");
    // the statement following a match is not in it
    check("match x:\n    case 1: pass\nmatch = 1\n", "match x:\n    case 1:\n        pass\nmatch = 1\n");

    // a match statement is a compound statement
    REQUIRE(parse_fails("if a: match x:\n    case 1: pass\n"));
    REQUIRE(parse_fails("x = 1; match x:\n    case 1: pass\n"));
    REQUIRE(!parse_fails("if a: match = 1\n"));
    REQUIRE(!parse_fails("x = 1; match = 1\n"));
    REQUIRE(parse_fails("match x:\n    pass\n"));
    REQUIRE(parse_fails("match x\n"));
}

// Nodes keep where they start and end, assignments own their target and start at it
TEST_CASE("Parser_Locations") {
    String       code = "def f(xs):\n    total: i32 = xs + 1\n    total += 1\n    a = b = total\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());

    FunctionDef* f   = cast<FunctionDef>(mod.body[0]);
    AnnAssign*   ann = cast<AnnAssign>(f->body[0]);
    REQUIRE(ann != nullptr);
    REQUIRE(ann->lineno == 2);
    REQUIRE(ann->col_offset == 4);

    Name* target = cast<Name>(ann->target);
    REQUIRE(target->col_offset == 4);
    REQUIRE(target->end_col_offset.value() == 9);
    REQUIRE(get_parent_stmt(target) == ann);

    BinOp* value = cast<BinOp>(ann->value.value());
    REQUIRE(cast<Name>(value->left)->col_offset == 17);

    AugAssign* aug = cast<AugAssign>(f->body[1]);
    REQUIRE(aug->col_offset == 4);
    REQUIRE(get_parent_stmt(aug->target) == aug);

    Assign* assign = cast<Assign>(f->body[2]);
    REQUIRE(assign->col_offset == 4);
    REQUIRE(get_parent_stmt(assign->targets[0]) == assign);
}

// the statements and expressions starting with a keyword start at the keyword (python's col_offset)
TEST_CASE("Parser_Keyword_Locations") {
    // the first statement of the body of `def f(a):`
    std::vector<std::unique_ptr<Module>> modules;
    auto stmt = [&modules](String const& line, int col) {
        String       code = "def f(a):\n    " + line + "\n";
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        modules.push_back(std::make_unique<Module>());
        Module* mod = modules.back().get();
        parser.parse_to_module(mod);
        INFO(code);
        REQUIRE(!parser.has_errors());
        StmtNode* first = cast<FunctionDef>(mod->body[0])->body[0];
        CHECK(first->lineno == 2);
        CHECK(first->col_offset == col);
        return first;
    };
    auto value = [](StmtNode* stmt) -> ExprNode* {
        if (Assign* assign = cast<Assign>(stmt)) {
            return assign->value;
        }
        if (Return* ret = cast<Return>(stmt)) {
            return ret->value.value();
        }
        return cast<Expr>(stmt)->value;
    };
    auto at = [](ExprNode* e, int col, int end) {
        INFO(str(e));
        CHECK(e->col_offset == col);
        if (end >= 0) {
            CHECK((e->end_col_offset.has_value() ? e->end_col_offset.value() : -1) == end);
        }
    };

    // python3.12 ast.parse
    stmt("pass", 4);
    stmt("break", 4);
    stmt("continue", 4);
    stmt("del a", 4);
    stmt("global g", 4);
    stmt("import os", 4);
    stmt("from os import path", 4);
    stmt("raise ValueError", 4);
    stmt("assert a, b", 4);
    stmt("if a: pass", 4);
    stmt("while a: pass", 4);
    stmt("for i in a: pass", 4);
    stmt("with a: pass", 4);
    stmt("def g(): pass", 4);
    stmt("class C: pass", 4);
    stmt("try: pass\n    finally: pass", 4);
    stmt("match a:\n        case 1: pass", 4);
    at(value(stmt("return None", 4)), 11, 15);
    at(value(stmt("x = True", 4)), 8, 12);
    at(value(stmt("x = not a", 4)), 8, 13);
    at(value(stmt("x = lambda: a", 4)), 8, 17);
    at(value(stmt("x = yield a", 4)), 8, 15);
    at(value(stmt("x = (None, False)", 4)), 8, 21);
    at(cast<TupleExpr>(value(stmt("x = (None, False)", 4)))->elts[1], 15, 20);
    stmt("None", 4);
    stmt("a", 4);
    stmt("yield a", 4);
}

// The locations of the nodes compared with python's are python's: the expected
// "<kind> lineno:col_offset-end_lineno:end_col_offset" of every node of a snippet come from
// python3.12 ast.parse (ast.walk on the expr / stmt / pattern nodes and on the arg, keyword,
// alias and ExceptHandler nodes, Tuple named TupleExpr, ...).
// Not compared: f-strings (JoinedStr, FormattedValue), the If of an `elif` (a test of its If
// in lython), the name of a type alias (an identifier in lython), the comprehensions, the
// with items, the match cases and the `arguments` of a def (python gives them no location).
// The node lists are generated: add a snippet with an empty list (`{"x = a\n", {}},`) and run
// `python3.12 scripts/gen_python_locations.py` (`--check` to verify they are up to date)
struct PythonLocations {
    String        code;
    Array<String> nodes;
};

// clang-format off
Array<PythonLocations> python_locations = {
    {"x = [(lambda: x, lambda v: v) for x in y]\n",
     {"Assign 1:0-1:41", "Lambda 1:17-1:28", "Lambda 1:6-1:15", "ListComp 1:4-1:41", "Name 1:0-1:1", "Name 1:14-1:15", "Name 1:27-1:28", "Name 1:34-1:35", "Name 1:39-1:40", "TupleExpr 1:5-1:29", "arg 1:24-1:25"}},
    {"x = a[(1, 2):3, z[lambda a=1: a:2]]\n",
     {"Assign 1:0-1:35", "Constant 1:10-1:11", "Constant 1:13-1:14", "Constant 1:27-1:28", "Constant 1:32-1:33", "Constant 1:7-1:8", "Lambda 1:18-1:31", "Name 1:0-1:1", "Name 1:16-1:17", "Name 1:30-1:31", "Name 1:4-1:5", "Slice 1:18-1:33", "Slice 1:6-1:14", "Subscript 1:16-1:34", "Subscript 1:4-1:35", "TupleExpr 1:6-1:12", "TupleExpr 1:6-1:34", "arg 1:25-1:26"}},
    {"x = [i for i in (a if b else c) if f(d if e else g)]\n",
     {"Assign 1:0-1:52", "Call 1:35-1:51", "IfExp 1:17-1:30", "IfExp 1:37-1:50", "ListComp 1:4-1:52", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:17-1:18", "Name 1:22-1:23", "Name 1:29-1:30", "Name 1:35-1:36", "Name 1:37-1:38", "Name 1:42-1:43", "Name 1:49-1:50", "Name 1:5-1:6"}},
    {"x = a + b * c\n",
     {"Assign 1:0-1:13", "BinOp 1:4-1:13", "BinOp 1:8-1:13", "Name 1:0-1:1", "Name 1:12-1:13", "Name 1:4-1:5", "Name 1:8-1:9"}},
    {"a - b\n",
     {"BinOp 1:0-1:5", "Expr 1:0-1:5", "Name 1:0-1:1", "Name 1:4-1:5"}},
    {"x = (a + b) * c\n",
     {"Assign 1:0-1:15", "BinOp 1:4-1:15", "BinOp 1:5-1:10", "Name 1:0-1:1", "Name 1:14-1:15", "Name 1:5-1:6", "Name 1:9-1:10"}},
    {"x = a and b or not c\n",
     {"Assign 1:0-1:20", "BoolOp 1:4-1:11", "BoolOp 1:4-1:20", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:19-1:20", "Name 1:4-1:5", "UnaryOp 1:15-1:20"}},
    {"x = a < b <= c\n",
     {"Assign 1:0-1:14", "Compare 1:4-1:14", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:4-1:5", "Name 1:8-1:9"}},
    {"f(a, b=1, *c, **d)\n",
     {"Call 1:0-1:18", "Constant 1:7-1:8", "Expr 1:0-1:18", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:16-1:17", "Name 1:2-1:3", "Starred 1:10-1:12", "keyword 1:14-1:17", "keyword 1:5-1:8"}},
    {"x = f(a)(b)\n",
     {"Assign 1:0-1:11", "Call 1:4-1:11", "Call 1:4-1:8", "Name 1:0-1:1", "Name 1:4-1:5", "Name 1:6-1:7", "Name 1:9-1:10"}},
    {"x = a.b.c\n",
     {"Assign 1:0-1:9", "Attribute 1:4-1:7", "Attribute 1:4-1:9", "Name 1:0-1:1", "Name 1:4-1:5"}},
    {"x = a[1][2:3]\n",
     {"Assign 1:0-1:13", "Constant 1:11-1:12", "Constant 1:6-1:7", "Constant 1:9-1:10", "Name 1:0-1:1", "Name 1:4-1:5", "Slice 1:9-1:12", "Subscript 1:4-1:13", "Subscript 1:4-1:8"}},
    {"x = a[1, 2]\n",
     {"Assign 1:0-1:11", "Constant 1:6-1:7", "Constant 1:9-1:10", "Name 1:0-1:1", "Name 1:4-1:5", "Subscript 1:4-1:11", "TupleExpr 1:6-1:10"}},
    {"x = b if a else c\n",
     {"Assign 1:0-1:17", "IfExp 1:4-1:17", "Name 1:0-1:1", "Name 1:16-1:17", "Name 1:4-1:5", "Name 1:9-1:10"}},
    {"f = lambda a, b=1: a + b\n",
     {"Assign 1:0-1:24", "BinOp 1:19-1:24", "Constant 1:16-1:17", "Lambda 1:4-1:24", "Name 1:0-1:1", "Name 1:19-1:20", "Name 1:23-1:24", "arg 1:11-1:12", "arg 1:14-1:15"}},
    {"x = [i * 2 for i in y if i]\n",
     {"Assign 1:0-1:27", "BinOp 1:5-1:10", "Constant 1:9-1:10", "ListComp 1:4-1:27", "Name 1:0-1:1", "Name 1:15-1:16", "Name 1:20-1:21", "Name 1:25-1:26", "Name 1:5-1:6"}},
    {"x = {i: j for i, j in y}\n",
     {"Assign 1:0-1:24", "DictComp 1:4-1:24", "Name 1:0-1:1", "Name 1:14-1:15", "Name 1:17-1:18", "Name 1:22-1:23", "Name 1:5-1:6", "Name 1:8-1:9", "TupleExpr 1:14-1:18"}},
    {"x = {i for i in y}\n",
     {"Assign 1:0-1:18", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:16-1:17", "Name 1:5-1:6", "SetComp 1:4-1:18"}},
    {"x = (i for i in y)\n",
     {"Assign 1:0-1:18", "GeneratorExp 1:4-1:18", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:16-1:17", "Name 1:5-1:6"}},
    {"f(i for i in y)\n",
     {"Call 1:0-1:15", "Expr 1:0-1:15", "GeneratorExp 1:1-1:15", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:2-1:3", "Name 1:8-1:9"}},
    {"a, *b = c\n",
     {"Assign 1:0-1:9", "Name 1:0-1:1", "Name 1:4-1:5", "Name 1:8-1:9", "Starred 1:3-1:5", "TupleExpr 1:0-1:5"}},
    {"x = [*a, *b]\n",
     {"Assign 1:0-1:12", "ListExpr 1:4-1:12", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:6-1:7", "Starred 1:5-1:7", "Starred 1:9-1:11"}},
    {"x = -a ** 2\n",
     {"Assign 1:0-1:11", "BinOp 1:5-1:11", "Constant 1:10-1:11", "Name 1:0-1:1", "Name 1:5-1:6", "UnaryOp 1:4-1:11"}},
    {"x = (yield a)\n",
     {"Assign 1:0-1:13", "Name 1:0-1:1", "Name 1:11-1:12", "Yield 1:5-1:12"}},
    {"x = await a\n",
     {"Assign 1:0-1:11", "Await 1:4-1:11", "Name 1:0-1:1", "Name 1:10-1:11"}},
    {"x = [1, 2]\n",
     {"Assign 1:0-1:10", "Constant 1:5-1:6", "Constant 1:8-1:9", "ListExpr 1:4-1:10", "Name 1:0-1:1"}},
    {"x = (1, 2)\n",
     {"Assign 1:0-1:10", "Constant 1:5-1:6", "Constant 1:8-1:9", "Name 1:0-1:1", "TupleExpr 1:4-1:10"}},
    {"x = 1, 2\n",
     {"Assign 1:0-1:8", "Constant 1:4-1:5", "Constant 1:7-1:8", "Name 1:0-1:1", "TupleExpr 1:4-1:8"}},
    {"x = {1: 2}\n",
     {"Assign 1:0-1:10", "Constant 1:5-1:6", "Constant 1:8-1:9", "DictExpr 1:4-1:10", "Name 1:0-1:1"}},
    {"x = {1, 2}\n",
     {"Assign 1:0-1:10", "Constant 1:5-1:6", "Constant 1:8-1:9", "Name 1:0-1:1", "SetExpr 1:4-1:10"}},
    {"x[1] += f(a)\n",
     {"AugAssign 1:0-1:12", "Call 1:8-1:12", "Constant 1:2-1:3", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:8-1:9", "Subscript 1:0-1:4"}},
    {"x: int = 1\n",
     {"AnnAssign 1:0-1:10", "Constant 1:9-1:10", "Name 1:0-1:1", "Name 1:3-1:6"}},
    {"return a + b\n",
     {"BinOp 1:7-1:12", "Name 1:11-1:12", "Name 1:7-1:8", "Return 1:0-1:12"}},
    {"del a, b[1]\n",
     {"Constant 1:9-1:10", "Delete 1:0-1:11", "Name 1:4-1:5", "Name 1:7-1:8", "Subscript 1:7-1:11"}},
    {"assert a, b\n",
     {"Assert 1:0-1:11", "Name 1:10-1:11", "Name 1:7-1:8"}},
    {"raise E from c\n",
     {"Name 1:13-1:14", "Name 1:6-1:7", "Raise 1:0-1:14"}},
    {"import a.b as c\n",
     {"Import 1:0-1:15", "alias 1:7-1:15"}},
    {"from a import b\n",
     {"ImportFrom 1:0-1:15", "alias 1:14-1:15"}},
    {"global g\n",
     {"Global 1:0-1:8"}},
    {"if a:\n    b = 1\nelif c:\n    d\nelse:\n    e\n",
     {"Assign 2:4-2:9", "Constant 2:8-2:9", "Expr 4:4-4:5", "Expr 6:4-6:5", "If 1:0-6:5", "Name 1:3-1:4", "Name 2:4-2:5", "Name 3:5-3:6", "Name 4:4-4:5", "Name 6:4-6:5"}},
    {"while a:\n    b\nelse:\n    c\n",
     {"Expr 2:4-2:5", "Expr 4:4-4:5", "Name 1:6-1:7", "Name 2:4-2:5", "Name 4:4-4:5", "While 1:0-4:5"}},
    {"for i in a:\n    b\n",
     {"Expr 2:4-2:5", "For 1:0-2:5", "Name 1:4-1:5", "Name 1:9-1:10", "Name 2:4-2:5"}},
    {"with a as b, c:\n    d\n",
     {"Expr 2:4-2:5", "Name 1:10-1:11", "Name 1:13-1:14", "Name 1:5-1:6", "Name 2:4-2:5", "With 1:0-2:5"}},
    {"try:\n    a\nexcept E as e:\n    b\nfinally:\n    c\n",
     {"ExceptHandler 3:0-4:5", "Expr 2:4-2:5", "Expr 4:4-4:5", "Expr 6:4-6:5", "Name 2:4-2:5", "Name 3:7-3:8", "Name 4:4-4:5", "Name 6:4-6:5", "Try 1:0-6:5"}},
    {"def f(a, b=1) -> int:\n    return a\n",
     {"Constant 1:11-1:12", "FunctionDef 1:0-2:12", "Name 1:17-1:20", "Name 2:11-2:12", "Return 2:4-2:12", "arg 1:6-1:7", "arg 1:9-1:10"}},
    {"@deco\ndef f():\n    pass\n",
     {"FunctionDef 2:0-3:8", "Name 1:1-1:5", "Pass 3:4-3:8"}},
    {"class C(B):\n    x = 1\n    def m(self):\n        return self.x\n",
     {"Assign 2:4-2:9", "Attribute 4:15-4:21", "ClassDef 1:0-4:21", "Constant 2:8-2:9", "FunctionDef 3:4-4:21", "Name 1:8-1:9", "Name 2:4-2:5", "Name 4:15-4:19", "Return 4:8-4:21", "arg 3:10-3:14"}},
    {"x = (n := 10)\n",
     {"Assign 1:0-1:13", "Constant 1:10-1:12", "Name 1:0-1:1", "Name 1:5-1:6", "NamedExpr 1:5-1:12"}},
    {"x = a.b(c).d[e]\n",
     {"Assign 1:0-1:15", "Attribute 1:4-1:12", "Attribute 1:4-1:7", "Call 1:4-1:10", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:4-1:5", "Name 1:8-1:9", "Subscript 1:4-1:15"}},
    {"x = (a +\n     b)\n",
     {"Assign 1:0-2:7", "BinOp 1:5-2:6", "Name 1:0-1:1", "Name 1:5-1:6", "Name 2:5-2:6"}},
    {"x = f(\n    a,\n    b,\n)\n",
     {"Assign 1:0-4:1", "Call 1:4-4:1", "Name 1:0-1:1", "Name 1:4-1:5", "Name 2:4-2:5", "Name 3:4-3:5"}},
    {"x = a if b else (c if d else e)\n",
     {"Assign 1:0-1:31", "IfExp 1:17-1:30", "IfExp 1:4-1:31", "Name 1:0-1:1", "Name 1:17-1:18", "Name 1:22-1:23", "Name 1:29-1:30", "Name 1:4-1:5", "Name 1:9-1:10"}},
    {"x = a[b:c:d]\n",
     {"Assign 1:0-1:12", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:4-1:5", "Name 1:6-1:7", "Name 1:8-1:9", "Slice 1:6-1:11", "Subscript 1:4-1:12"}},
    {"x = a[:]\n",
     {"Assign 1:0-1:8", "Name 1:0-1:1", "Name 1:4-1:5", "Slice 1:6-1:7", "Subscript 1:4-1:8"}},
    {"f(a)[0].b\n",
     {"Attribute 1:0-1:9", "Call 1:0-1:4", "Constant 1:5-1:6", "Expr 1:0-1:9", "Name 1:0-1:1", "Name 1:2-1:3", "Subscript 1:0-1:7"}},
    {"x = 'a' 'b'\n",
     {"Assign 1:0-1:11", "Constant 1:4-1:11", "Name 1:0-1:1"}},
    {"x = not a\n",
     {"Assign 1:0-1:9", "Name 1:0-1:1", "Name 1:8-1:9", "UnaryOp 1:4-1:9"}},
    {"x = a is not b\n",
     {"Assign 1:0-1:14", "Compare 1:4-1:14", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:4-1:5"}},
    {"x = a not in b\n",
     {"Assign 1:0-1:14", "Compare 1:4-1:14", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:4-1:5"}},
    {"pass\n",
     {"Pass 1:0-1:4"}},
    {"break\n",
     {"Break 1:0-1:5"}},
    {"type X = int\n",
     {"Name 1:9-1:12", "TypeAlias 1:0-1:12"}},
    {"match a:\n    case 1:\n        pass\n",
     {"Constant 2:9-2:10", "Match 1:0-3:12", "MatchValue 2:9-2:10", "Name 1:6-1:7", "Pass 3:8-3:12"}},
    {"x = (a).b\n",
     {"Assign 1:0-1:9", "Attribute 1:4-1:9", "Name 1:0-1:1", "Name 1:5-1:6"}},
    {"x = (f)(a)\n",
     {"Assign 1:0-1:10", "Call 1:4-1:10", "Name 1:0-1:1", "Name 1:5-1:6", "Name 1:8-1:9"}},
    {"x = (a)[1]\n",
     {"Assign 1:0-1:10", "Constant 1:8-1:9", "Name 1:0-1:1", "Name 1:5-1:6", "Subscript 1:4-1:10"}},
    {"x = ((a + b)) * c\n",
     {"Assign 1:0-1:17", "BinOp 1:4-1:17", "BinOp 1:6-1:11", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:16-1:17", "Name 1:6-1:7"}},
    {"x = -(a + b)\n",
     {"Assign 1:0-1:12", "BinOp 1:6-1:11", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:6-1:7", "UnaryOp 1:4-1:12"}},
    {"x = not (a)\n",
     {"Assign 1:0-1:11", "Name 1:0-1:1", "Name 1:9-1:10", "UnaryOp 1:4-1:11"}},
    {"x = a < (b)\n",
     {"Assign 1:0-1:11", "Compare 1:4-1:11", "Name 1:0-1:1", "Name 1:4-1:5", "Name 1:9-1:10"}},
    {"x = a[(1), 2]\n",
     {"Assign 1:0-1:13", "Constant 1:11-1:12", "Constant 1:7-1:8", "Name 1:0-1:1", "Name 1:4-1:5", "Subscript 1:4-1:13", "TupleExpr 1:6-1:12"}},
    {"x = *a, b\n",
     {"Assign 1:0-1:9", "Name 1:0-1:1", "Name 1:5-1:6", "Name 1:8-1:9", "Starred 1:4-1:6", "TupleExpr 1:4-1:9"}},
    {"def f():\n    return a, b\n",
     {"FunctionDef 1:0-2:15", "Name 2:11-2:12", "Name 2:14-2:15", "Return 2:4-2:15", "TupleExpr 2:11-2:15"}},
    {"for a, b in c:\n    pass\nelse:\n    d\n",
     {"Expr 4:4-4:5", "For 1:0-4:5", "Name 1:12-1:13", "Name 1:4-1:5", "Name 1:7-1:8", "Name 4:4-4:5", "Pass 2:4-2:8", "TupleExpr 1:4-1:8"}},
    {"for (a, b) in c:\n    pass\n",
     {"For 1:0-2:8", "Name 1:14-1:15", "Name 1:5-1:6", "Name 1:8-1:9", "Pass 2:4-2:8", "TupleExpr 1:4-1:10"}},
    {"with (a) as b:\n    pass\n",
     {"Name 1:12-1:13", "Name 1:6-1:7", "Pass 2:4-2:8", "With 1:0-2:8"}},
    {"async def f():\n    await g()\n    async for i in a:\n        pass\n    async with a as b:\n        pass\n",
     {"Await 2:4-2:13", "Call 2:10-2:13", "Expr 2:4-2:13", "For 3:4-4:12", "FunctionDef 1:0-6:12", "Name 2:10-2:11", "Name 3:14-3:15", "Name 3:19-3:20", "Name 5:15-5:16", "Name 5:20-5:21", "Pass 4:8-4:12", "Pass 6:8-6:12", "With 5:4-6:12"}},
    {"def g():\n    yield\n    yield from a\n    x = yield\n",
     {"Assign 4:4-4:13", "Expr 2:4-2:9", "Expr 3:4-3:16", "FunctionDef 1:0-4:13", "Name 3:15-3:16", "Name 4:4-4:5", "Yield 2:4-2:9", "Yield 4:8-4:13", "YieldFrom 3:4-3:16"}},
    {"def f():\n    nonlocal a\n    global b\n",
     {"FunctionDef 1:0-3:12", "Global 3:4-3:12", "Nonlocal 2:4-2:14"}},
    {"x: int\n",
     {"AnnAssign 1:0-1:6", "Name 1:0-1:1", "Name 1:3-1:6"}},
    {"del (a)\n",
     {"Delete 1:0-1:7", "Name 1:5-1:6"}},
    {"assert (a)\n",
     {"Assert 1:0-1:10", "Name 1:8-1:9"}},
    {"raise\n",
     {"Raise 1:0-1:5"}},
    {"import a, b\n",
     {"Import 1:0-1:11", "alias 1:10-1:11", "alias 1:7-1:8"}},
    {"from . import (a, b)\n",
     {"ImportFrom 1:0-1:20", "alias 1:15-1:16", "alias 1:18-1:19"}},
    {"try:\n    a\nexcept E:\n    b\nelse:\n    c\n",
     {"ExceptHandler 3:0-4:5", "Expr 2:4-2:5", "Expr 4:4-4:5", "Expr 6:4-6:5", "Name 2:4-2:5", "Name 3:7-3:8", "Name 4:4-4:5", "Name 6:4-6:5", "Try 1:0-6:5"}},
    {"@a.b(c)\n@d\nclass C(B, metaclass=M):\n    pass\n",
     {"Attribute 1:1-1:4", "Call 1:1-1:7", "ClassDef 3:0-4:8", "Name 1:1-1:2", "Name 1:5-1:6", "Name 2:1-2:2", "Name 3:21-3:22", "Name 3:8-3:9", "Pass 4:4-4:8", "keyword 3:11-3:22"}},
    {"match a:\n    case 1:\n        pass\n    case [b, *c]:\n        d = 1\n",
     {"Assign 5:8-5:13", "Constant 2:9-2:10", "Constant 5:12-5:13", "Match 1:0-5:13", "MatchAs 4:10-4:11", "MatchSequence 4:9-4:16", "MatchStar 4:13-4:15", "MatchValue 2:9-2:10", "Name 1:6-1:7", "Name 5:8-5:9", "Pass 3:8-3:12"}},
    {"x = lambda: a if b else c\n",
     {"Assign 1:0-1:25", "IfExp 1:12-1:25", "Lambda 1:4-1:25", "Name 1:0-1:1", "Name 1:12-1:13", "Name 1:17-1:18", "Name 1:24-1:25"}},
    {"x = a[b:]\n",
     {"Assign 1:0-1:9", "Name 1:0-1:1", "Name 1:4-1:5", "Name 1:6-1:7", "Slice 1:6-1:8", "Subscript 1:4-1:9"}},
    {"x = a[::2]\n",
     {"Assign 1:0-1:10", "Constant 1:8-1:9", "Name 1:0-1:1", "Name 1:4-1:5", "Slice 1:6-1:9", "Subscript 1:4-1:10"}},
    {"def f():\n    def g():\n        pass\n    return g\n",
     {"FunctionDef 1:0-4:12", "FunctionDef 2:4-3:12", "Name 4:11-4:12", "Pass 3:8-3:12", "Return 4:4-4:12"}},
    {"x = 1  # comment\n",
     {"Assign 1:0-1:5", "Constant 1:4-1:5", "Name 1:0-1:1"}},
    {"a = 1; b = 2\n",
     {"Assign 1:0-1:5", "Assign 1:7-1:12", "Constant 1:11-1:12", "Constant 1:4-1:5", "Name 1:0-1:1", "Name 1:7-1:8"}},
    {"x = a + \\\n    b\n",
     {"Assign 1:0-2:5", "BinOp 1:4-2:5", "Name 1:0-1:1", "Name 1:4-1:5", "Name 2:4-2:5"}},
    {"x = ('a'\n     'b')\n",
     {"Assign 1:0-2:9", "Constant 1:5-2:8", "Name 1:0-1:1"}},
    {"x = ...\n",
     {"Assign 1:0-1:7", "Constant 1:4-1:7", "Name 1:0-1:1"}},
    {"f(lambda a: a, *b)\n",
     {"Call 1:0-1:18", "Expr 1:0-1:18", "Lambda 1:2-1:13", "Name 1:0-1:1", "Name 1:12-1:13", "Name 1:16-1:17", "Starred 1:15-1:17", "arg 1:9-1:10"}},
    {"x = [i for i in a for j in i if j if i]\n",
     {"Assign 1:0-1:39", "ListComp 1:4-1:39", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:16-1:17", "Name 1:22-1:23", "Name 1:27-1:28", "Name 1:32-1:33", "Name 1:37-1:38", "Name 1:5-1:6"}},
    {"x = {**a, 'b': 1}\n",
     {"Assign 1:0-1:17", "Constant 1:10-1:13", "Constant 1:15-1:16", "DictExpr 1:4-1:17", "Name 1:0-1:1", "Name 1:7-1:8"}},
    {"x = a.b(c)[d].e(f)\n",
     {"Assign 1:0-1:18", "Attribute 1:4-1:15", "Attribute 1:4-1:7", "Call 1:4-1:10", "Call 1:4-1:18", "Name 1:0-1:1", "Name 1:11-1:12", "Name 1:16-1:17", "Name 1:4-1:5", "Name 1:8-1:9", "Subscript 1:4-1:13"}},
    {"x = a or b and c\n",
     {"Assign 1:0-1:16", "BoolOp 1:4-1:16", "BoolOp 1:9-1:16", "Name 1:0-1:1", "Name 1:15-1:16", "Name 1:4-1:5", "Name 1:9-1:10"}},
    {"x = a if b else c if d else e\n",
     {"Assign 1:0-1:29", "IfExp 1:16-1:29", "IfExp 1:4-1:29", "Name 1:0-1:1", "Name 1:16-1:17", "Name 1:21-1:22", "Name 1:28-1:29", "Name 1:4-1:5", "Name 1:9-1:10"}},
    {"x = (a, b)[0]\n",
     {"Assign 1:0-1:13", "Constant 1:11-1:12", "Name 1:0-1:1", "Name 1:5-1:6", "Name 1:8-1:9", "Subscript 1:4-1:13", "TupleExpr 1:4-1:10"}},
    {"while a:\n    if b:\n        break\n    continue\n",
     {"Break 3:8-3:13", "Continue 4:4-4:12", "If 2:4-3:13", "Name 1:6-1:7", "Name 2:7-2:8", "While 1:0-4:12"}},
    {"x = f(a)(b)(c)\n",
     {"Assign 1:0-1:14", "Call 1:4-1:11", "Call 1:4-1:14", "Call 1:4-1:8", "Name 1:0-1:1", "Name 1:12-1:13", "Name 1:4-1:5", "Name 1:6-1:7", "Name 1:9-1:10"}},
    {"x = (\n    1,\n    2,\n)\n",
     {"Assign 1:0-4:1", "Constant 2:4-2:5", "Constant 3:4-3:5", "Name 1:0-1:1", "TupleExpr 1:4-4:1"}},
    {"x = a @ b // c % d\n",
     {"Assign 1:0-1:18", "BinOp 1:4-1:14", "BinOp 1:4-1:18", "BinOp 1:4-1:9", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:17-1:18", "Name 1:4-1:5", "Name 1:8-1:9"}},
    {"x = a | b ^ c & d << e >> f\n",
     {"Assign 1:0-1:27", "BinOp 1:12-1:27", "BinOp 1:16-1:22", "BinOp 1:16-1:27", "BinOp 1:4-1:27", "BinOp 1:8-1:27", "Name 1:0-1:1", "Name 1:12-1:13", "Name 1:16-1:17", "Name 1:21-1:22", "Name 1:26-1:27", "Name 1:4-1:5", "Name 1:8-1:9"}},
    {"x = a ** -b\n",
     {"Assign 1:0-1:11", "BinOp 1:4-1:11", "Name 1:0-1:1", "Name 1:10-1:11", "Name 1:4-1:5", "UnaryOp 1:9-1:11"}},
    {"x = ~a\n",
     {"Assign 1:0-1:6", "Name 1:0-1:1", "Name 1:5-1:6", "UnaryOp 1:4-1:6"}},
    {"if a:\n    pass\nelif b:\n    pass\n",
     {"If 1:0-4:8", "Name 1:3-1:4", "Name 3:5-3:6", "Pass 2:4-2:8", "Pass 4:4-4:8"}},
    {"x = [\n    i\n    for i in a\n]\n",
     {"Assign 1:0-4:1", "ListComp 1:4-4:1", "Name 1:0-1:1", "Name 2:4-2:5", "Name 3:13-3:14", "Name 3:8-3:9"}},
    {"x = f\"{a}\" + b\n",
     {"Assign 1:0-1:14", "BinOp 1:4-1:14", "Name 1:0-1:1", "Name 1:13-1:14", "Name 1:7-1:8"}},
    {"match a:\n    case [b, *c] | {1: d, **e} | P(x, y=z) as w if g:\n        pass\n    case (1 | 2) | None | -1 | a.b:\n        pass\n    case _:\n        pass\n",
     {"Attribute 4:31-4:34", "Constant 2:20-2:21", "Constant 4:10-4:11", "Constant 4:14-4:15", "Constant 4:27-4:28", "Match 1:0-7:12", "MatchAs 2:10-2:11", "MatchAs 2:23-2:24", "MatchAs 2:35-2:36", "MatchAs 2:40-2:41", "MatchAs 2:9-2:47", "MatchAs 6:9-6:10", "MatchClass 2:33-2:42", "MatchMapping 2:19-2:30", "MatchOr 2:9-2:42", "MatchOr 4:10-4:15", "MatchOr 4:9-4:34", "MatchSequence 2:9-2:16", "MatchSingleton 4:19-4:23", "MatchStar 2:13-2:15", "MatchValue 4:10-4:11", "MatchValue 4:14-4:15", "MatchValue 4:26-4:28", "MatchValue 4:31-4:34", "Name 1:6-1:7", "Name 2:33-2:34", "Name 2:51-2:52", "Name 4:31-4:32", "Pass 3:8-3:12", "Pass 5:8-5:12", "Pass 7:8-7:12", "UnaryOp 4:26-4:28"}},
    {"match a:\n    case b, *_:\n        pass\n    case [x, (y | z) as w]:\n        pass\n    case {\"k\": v, **rest}:\n        pass\n    case str() | bytes(b):\n        pass\n    case 1.5 | \"s\" | True:\n        pass\n",
     {"Constant 10:15-10:18", "Constant 10:9-10:12", "Constant 6:10-6:13", "Match 1:0-11:12", "MatchAs 2:9-2:10", "MatchAs 4:10-4:11", "MatchAs 4:13-4:25", "MatchAs 4:14-4:15", "MatchAs 4:18-4:19", "MatchAs 6:15-6:16", "MatchAs 8:23-8:24", "MatchClass 8:17-8:25", "MatchClass 8:9-8:14", "MatchMapping 6:9-6:25", "MatchOr 10:9-10:25", "MatchOr 4:14-4:19", "MatchOr 8:9-8:25", "MatchSequence 2:9-2:14", "MatchSequence 4:9-4:26", "MatchSingleton 10:21-10:25", "MatchStar 2:12-2:14", "MatchValue 10:15-10:18", "MatchValue 10:9-10:12", "Name 1:6-1:7", "Name 8:17-8:22", "Name 8:9-8:12", "Pass 11:8-11:12", "Pass 3:8-3:12", "Pass 5:8-5:12", "Pass 7:8-7:12", "Pass 9:8-9:12"}},
    {"if (a and\n        b):\n    pass\n",
     {"BoolOp 1:4-2:9", "If 1:0-3:8", "Name 1:4-1:5", "Name 2:8-2:9", "Pass 3:4-3:8"}},
    {"x = [\n    f(a)\n    for a in b\n    if a\n]\n",
     {"Assign 1:0-5:1", "Call 2:4-2:8", "ListComp 1:4-5:1", "Name 1:0-1:1", "Name 2:4-2:5", "Name 2:6-2:7", "Name 3:13-3:14", "Name 3:8-3:9", "Name 4:7-4:8"}},
    {"try:\n    f()\nexcept* (E, F) as e:\n    g(e)\nexcept* G:\n    pass\nfinally:\n    h()\n",
     {"Call 2:4-2:7", "Call 4:4-4:8", "Call 8:4-8:7", "ExceptHandler 3:0-4:8", "ExceptHandler 5:0-6:8", "Expr 2:4-2:7", "Expr 4:4-4:8", "Expr 8:4-8:7", "Name 2:4-2:5", "Name 3:12-3:13", "Name 3:9-3:10", "Name 4:4-4:5", "Name 4:6-4:7", "Name 5:8-5:9", "Name 8:4-8:5", "Pass 6:4-6:8", "Try 1:0-8:7", "TupleExpr 3:8-3:14"}},
    {"def f(a, b: int = 1, *args: str, c: bytes = None, **kw: float) -> bool: ...\n",
     {"Constant 1:18-1:19", "Constant 1:44-1:48", "Constant 1:72-1:75", "Expr 1:72-1:75", "FunctionDef 1:0-1:75", "Name 1:12-1:15", "Name 1:28-1:31", "Name 1:36-1:41", "Name 1:56-1:61", "Name 1:66-1:70", "arg 1:22-1:31", "arg 1:33-1:41", "arg 1:52-1:61", "arg 1:6-1:7", "arg 1:9-1:15"}},
    {"def g(a, /, b, *, c): ...\n",
     {"Constant 1:22-1:25", "Expr 1:22-1:25", "FunctionDef 1:0-1:25", "arg 1:12-1:13", "arg 1:18-1:19", "arg 1:6-1:7"}},
    {"x = lambda a, /, b, *, c: a\n",
     {"Assign 1:0-1:27", "Lambda 1:4-1:27", "Name 1:0-1:1", "Name 1:26-1:27", "arg 1:11-1:12", "arg 1:17-1:18", "arg 1:23-1:24"}},
    {"f(a =\n  1)\n",
     {"Call 1:0-2:4", "Constant 2:2-2:3", "Expr 1:0-2:4", "Name 1:0-1:1", "keyword 1:2-2:3"}},
    {"import a.b.c as d\n",
     {"Import 1:0-1:17", "alias 1:7-1:17"}},
    {"from m import (\n    x,\n    y as z,\n)\n",
     {"ImportFrom 1:0-4:1", "alias 2:4-2:5", "alias 3:4-3:10"}},
    {"from m import *\n",
     {"ImportFrom 1:0-1:15", "alias 1:14-1:15"}},
    {"try:\n    a\nexcept (E, F) as e:\n    b\nexcept G: pass\n",
     {"ExceptHandler 3:0-4:5", "ExceptHandler 5:0-5:14", "Expr 2:4-2:5", "Expr 4:4-4:5", "Name 2:4-2:5", "Name 3:11-3:12", "Name 3:8-3:9", "Name 4:4-4:5", "Name 5:7-5:8", "Pass 5:10-5:14", "Try 1:0-5:14", "TupleExpr 3:7-3:13"}},
    {"with a as b, c:\n    pass\n",
     {"Name 1:10-1:11", "Name 1:13-1:14", "Name 1:5-1:6", "Pass 2:4-2:8", "With 1:0-2:8"}},
    {"match a:\n    case [1, 2] | P(x) if g:\n        pass\n",
     {"Constant 2:10-2:11", "Constant 2:13-2:14", "Match 1:0-3:12", "MatchAs 2:20-2:21", "MatchClass 2:18-2:22", "MatchOr 2:9-2:22", "MatchSequence 2:9-2:15", "MatchValue 2:10-2:11", "MatchValue 2:13-2:14", "Name 1:6-1:7", "Name 2:18-2:19", "Name 2:26-2:27", "Pass 3:8-3:12"}},
    {"class C(B, metaclass=M): ...\n",
     {"ClassDef 1:0-1:28", "Constant 1:25-1:28", "Expr 1:25-1:28", "Name 1:21-1:22", "Name 1:8-1:9", "keyword 1:11-1:22"}},
    {"x = lambda a, b=1: a\n",
     {"Assign 1:0-1:20", "Constant 1:16-1:17", "Lambda 1:4-1:20", "Name 1:0-1:1", "Name 1:19-1:20", "arg 1:11-1:12", "arg 1:14-1:15"}},
};
// clang-format on

// the nodes whose location is compared with python's (see `Parser_Python_Locations` and
// scripts/gen_python_locations.py)
static Array<String> compared_kinds = {
    "Assign", "AnnAssign", "AugAssign", "Assert", "Attribute", "Await", "BinOp", "BoolOp",
    "Break", "Call", "ClassDef", "Compare", "Constant", "Continue", "Delete", "DictComp",
    "DictExpr", "Expr", "For", "FunctionDef", "GeneratorExp", "Global", "If", "IfExp",
    "Import", "ImportFrom", "Lambda", "ListComp", "ListExpr", "Match", "NamedExpr", "Name",
    "Nonlocal", "Pass", "Raise", "Return", "SetComp", "SetExpr", "Slice", "Starred",
    "Subscript", "Try", "TupleExpr", "TypeAlias", "UnaryOp", "While", "With", "Yield",
    "YieldFrom", "MatchValue", "MatchSingleton", "MatchSequence", "MatchMapping",
    "MatchClass", "MatchStar", "MatchAs", "MatchOr",
    // python gives a location to the arguments, the keywords, the aliases and the except
    // handlers too (not to the comprehensions, the with items, the match cases and the
    // `arguments` of a def): they are named after their python class in the expected data
    "arg", "keyword", "alias", "ExceptHandler"};

void collect_locations(GCObject* obj, Array<String>& out) {
    // the helper nodes (an arg, a keyword, an alias, an except handler) are not GC objects:
    // they are stored by value in their owner, collected through it.  The expected data names
    // them after their python class, the other nodes after their lython kind
    auto helper = [&](CommonAttributes const& attrs, char const* kind) {
        StringStream ss;
        ss << kind << " " << attrs.lineno << ":" << attrs.col_offset << "-"
           << (attrs.end_lineno.has_value() ? attrs.end_lineno.value() : -1) << ":"
           << (attrs.end_col_offset.has_value() ? attrs.end_col_offset.value() : -1);
        out.push_back(ss.str());
    };

    Node*             node  = dynamic_cast<Node*>(obj);
    CommonAttributes* attrs = dynamic_cast<CommonAttributes*>(obj);
    if (node != nullptr && attrs != nullptr) {
        String kind = str(node->kind);
        if (std::find(compared_kinds.begin(), compared_kinds.end(), kind) != compared_kinds.end()) {
            StringStream ss;
            ss << kind << " " << attrs->lineno << ":" << attrs->col_offset << "-"
               << (attrs->end_lineno.has_value() ? attrs->end_lineno.value() : -1) << ":"
               << (attrs->end_col_offset.has_value() ? attrs->end_col_offset.value() : -1);
            out.push_back(ss.str());
        }

        // the helper nodes of the statements and the expressions
        switch (node->kind) {
        case NodeKind::FunctionDef: {
            Arguments const& args = cast<FunctionDef>(node)->args;
            for (Arg const& arg: args.posonlyargs) {
                helper(arg, "arg");
            }
            for (Arg const& arg: args.args) {
                helper(arg, "arg");
            }
            for (Arg const& arg: args.kwonlyargs) {
                helper(arg, "arg");
            }
            if (args.vararg.has_value()) {
                helper(args.vararg.value(), "arg");
            }
            if (args.kwarg.has_value()) {
                helper(args.kwarg.value(), "arg");
            }
            break;
        }
        case NodeKind::Lambda: {
            Arguments const& args = cast<Lambda>(node)->args;
            for (Arg const& arg: args.posonlyargs) {
                helper(arg, "arg");
            }
            for (Arg const& arg: args.args) {
                helper(arg, "arg");
            }
            for (Arg const& arg: args.kwonlyargs) {
                helper(arg, "arg");
            }
            if (args.vararg.has_value()) {
                helper(args.vararg.value(), "arg");
            }
            if (args.kwarg.has_value()) {
                helper(args.kwarg.value(), "arg");
            }
            break;
        }
        case NodeKind::Call:
        case NodeKind::ClassDef: {
            Array<Keyword> const& keywords =
                node->kind == NodeKind::Call ? cast<Call>(node)->keywords : cast<ClassDef>(node)->keywords;
            for (Keyword const& kw: keywords) {
                helper(kw, "keyword");
            }
            break;
        }
        case NodeKind::Import:
        case NodeKind::ImportFrom: {
            Array<Alias> const& names =
                node->kind == NodeKind::Import ? cast<Import>(node)->names
                                               : cast<ImportFrom>(node)->names;
            for (Alias const& alias: names) {
                helper(alias, "alias");
            }
            break;
        }
        case NodeKind::Try: {
            for (ExceptHandler const& handler: cast<Try>(node)->handlers) {
                helper(handler, "ExceptHandler");
            }
            break;
        }
        default: break;
        }
    }
    for (GCObject* child: obj->get_children()) {
        collect_locations(child, out);
    }
}

TEST_CASE("Parser_Python_Locations") {
    for (PythonLocations const& expected: python_locations) {
        StringBuffer reader(expected.code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        INFO(expected.code);
        REQUIRE(!parser.has_errors());

        Array<String> nodes;
        collect_locations(&mod, nodes);
        std::sort(nodes.begin(), nodes.end());

        Array<String> wanted = expected.nodes;
        std::sort(wanted.begin(), wanted.end());
        CHECK(join("\n", nodes) == join("\n", wanted));
    }
}

// Every node of the tree, the module included
static void collect_nodes(GCObject* obj, Array<Node*>& out) {
    if (Node* node = dynamic_cast<Node*>(obj)) {
        out.push_back(node);
    }
    for (GCObject* child: obj->get_children()) {
        collect_nodes(child, out);
    }
}

static Array<uint32> node_ids(Array<Node*> const& nodes) {
    Array<uint32> ids;
    for (Node* node: nodes) {
        ids.push_back(node->node_id());
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

static String read_file(std::filesystem::path const& path) {
    std::ifstream     file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    return String(ss.str().c_str());
}

// Every node of a module gets a stable id: unique in its module, handed out in creation order
// (1 .. the number of nodes) and the same for the same source parsed twice. A node keeps its id
// when it is moved, when its location is taken from the parentheses around it and when a display
// is merged into another one.
TEST_CASE("Parser_NodeIds") {
    auto nodes_of = [](String const& code) {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = Unique<Module>(parser.parse_module());
        REQUIRE(!parser.has_errors());

        Array<Node*> nodes;
        collect_nodes(mod.get(), nodes);
        // the ids are read before the module is destroyed: the nodes it owns are freed with it
        Array<uint32> ids = node_ids(nodes);
        return std::make_pair(ids, uint32(ids.size()));
    };
    // the ids of a module are consecutive, starting at `first`, and each one is used once
    auto check_unique = [](Array<uint32> const& ids, uint32 count, uint32 first) {
        for (std::size_t i = 0; i < ids.size(); i++) {
            INFO(i);
            REQUIRE(ids[i] == first + uint32(i));
        }
        REQUIRE(count == uint32(ids.size()));
    };
    // the ids of a module are 1 .. count, each one once: the module parsed next is numbered
    // from 1 again, so the ids of a module do not depend on the modules parsed before it
    auto check_ids = [&](Array<uint32> const& ids, uint32 count) {
        check_unique(ids, count, 1);
    };

    String code = "def f(xs):\n    total: i32 = xs + 1\n    return [x for x in xs if x], {k: v}\n";
    auto [ids, count] = nodes_of(code);
    INFO(join(", ", ids));
    check_ids(ids, count);
    REQUIRE(count > 10);

    // the same source gives the same ids
    auto [again, again_count] = nodes_of(code);
    REQUIRE(again_count == count);
    REQUIRE(again == ids);

    // a different source is numbered the same way: the ids of a module are consecutive
    auto [other, other_count] = nodes_of("x = 1\n");
    check_ids(other, other_count);

    // a node built outside of a parse has no id
    Module standalone;
    REQUIRE(standalone.node_id() == 0);
    Name* name = standalone.new_object<Name>();
    REQUIRE(name->node_id() == 0);

    // the ids of the nodes of a module are the same when the module is parsed again
    auto [third, third_count] = nodes_of(code);
    REQUIRE(third_count == count);
    REQUIRE(third == ids);
}

// An edit of a module keeps the ids of the nodes it did not touch: the module is kept (the ids
// are not recomputed from the source) and every node that was there before is still there with
// its id. The nodes the edit makes are not numbered: the sequence of the module is closed when
// the parse is done (id 0, like the nodes sema and the lowering make)
TEST_CASE("Parser_NodeIds_Edit") {
    String       code = "x = 1\ny = 2\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    auto         mod = Unique<Module>(parser.parse_module());
    REQUIRE(!parser.has_errors());

    Array<Node*> nodes;
    collect_nodes(mod.get(), nodes);
    Array<uint32> before = node_ids(nodes);
    REQUIRE(before.size() > 4);
    REQUIRE(before[0] == 1);

    // the ids of the nodes the edit does not touch, read before it is made
    std::map<uint32, Node*> kept;
    for (Node* node: nodes) {
        kept.emplace(node->node_id(), node);
    }

    // the way a consumer edits a module in place: a new statement is made under the module and
    // appended to its body, nothing is deleted
    Assign* added = mod->new_object<Assign>();
    Name* target  = mod->new_object<Name>();
    target->id    = StringRef("z");
    target->ctx   = ExprContext::Store;
    added->targets.push_back(target);
    added->value = mod->new_object<Constant>(int32(3));
    mod->body.push_back(added);

    // every node that was there before is still there, with its id: an edit does not renumber
    // the module it edits
    for (auto const& [id, node]: kept) {
        INFO(id);
        REQUIRE(node->node_id() == id);
    }
    // the module of the edit is the one that was parsed: its id did not change
    REQUIRE(mod->node_id() == 1);

    // the nodes the edit made are not numbered: the sequence of the module was closed with the
    // parse, so they hold id 0 and cannot collide with the ids of the module
    REQUIRE(added->node_id() == 0);
    REQUIRE(target->node_id() == 0);
    REQUIRE(cast<Constant>(added->value)->node_id() == 0);
}

// the module is the first node of its module, its statements follow in source order
TEST_CASE("Parser_NodeIds_Order") {
    String       code = "def f(xs):\n    total: i32 = xs + 1\n    return [x for x in xs if x]\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    auto         mod = Unique<Module>(parser.parse_module());
    REQUIRE(!parser.has_errors());

    Array<Node*> nodes;
    collect_nodes(mod.get(), nodes);

    // the module is the first node of its module: its id is the first one of the module
    REQUIRE(nodes[0]->kind == NodeKind::Module);
    REQUIRE(nodes[0]->node_id() == 1);
    FunctionDef* fun = cast<FunctionDef>(mod->body[0]);
    REQUIRE(fun != nullptr);
    AnnAssign* ann = cast<AnnAssign>(fun->body[0]);
    Return*    ret = cast<Return>(fun->body[1]);
    REQUIRE(fun->node_id() < ann->node_id());
    REQUIRE(ann->node_id() < ret->node_id());
    // the statements of the body are numbered after the ones of the header
    REQUIRE(ret->value.value()->node_id() > ret->node_id());
}

// A node keeps its id when it changes parent, when its location is copied from the node it was
// written inside of, and when a display is merged into another one
TEST_CASE("Parser_NodeIds_Kept") {
    auto only = [](Module* mod, NodeKind kind) -> Node* {
        Array<Node*> nodes;
        collect_nodes(mod, nodes);
        Array<Node*> found;
        for (Node* node: nodes) {
            if (node->kind == kind) {
                found.push_back(node);
            }
        }
        REQUIRE(found.size() == 1);
        return found[0];
    };

    {
        // the parentheses around an expression: the node inside keeps its own id
        StringBuffer reader(String("x = (a + b) * c\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = Unique<Module>(parser.parse_module());
        REQUIRE(!parser.has_errors());

        Array<Node*> nodes;
        collect_nodes(mod.get(), nodes);
        // `(a + b) * c`: the two BinOp of the expression, the inner one is the left operand
        Array<BinOp*> bins;
        for (Node* node: nodes) {
            if (BinOp* bin = cast<BinOp>(node)) {
                bins.push_back(bin);
            }
        }
        REQUIRE(bins.size() == 2);
        BinOp* inner = nullptr;
        BinOp* outer = nullptr;
        for (BinOp* bin: bins) {
            if (bin->left != nullptr && cast<BinOp>(bin->left) != nullptr) {
                outer = bin;
            } else {
                inner = bin;
            }
        }
        REQUIRE(inner != nullptr);
        REQUIRE(outer != nullptr);
        REQUIRE(inner->node_id() != outer->node_id());
        REQUIRE(inner->node_id() != 0);
        REQUIRE(outer->node_id() != 0);
    }

    {
        // the implicit concatenation of two literals: one node is dropped, the other keeps its id
        StringBuffer reader(String("x = \"a\" 'b'\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = Unique<Module>(parser.parse_module());
        REQUIRE(!parser.has_errors());

        Constant* lit = cast<Constant>(only(mod.get(), NodeKind::Constant));
        REQUIRE(lit != nullptr);
        REQUIRE(lit->node_id() != 0);
    }

    {
        // a node moved to another parent (a comprehension target) keeps its id
        StringBuffer reader(String("x = [i for i in y]\n"));
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = Unique<Module>(parser.parse_module());
        REQUIRE(!parser.has_errors());

        ListComp* comp = cast<ListComp>(only(mod.get(), NodeKind::ListComp));
        REQUIRE(comp != nullptr);
        REQUIRE(comp->generators.size() == 1);
        ExprNode* target = comp->generators[0].target;
        REQUIRE(target != nullptr);
        REQUIRE(target->node_id() != 0);
        REQUIRE(target->node_id() != comp->node_id());
        // it is a child of the comprehension now
        bool found = false;
        for (GCObject* child: comp->get_children()) {
            found = found || child == target;
        }
        REQUIRE(found);
    }
}

// Every program of tests/rvm: each node of its module has an id (never 0, never twice), the ids
// are consecutive from 1 and parsing the program again gives the same ids
TEST_CASE("Parser_NodeIds_Programs") {
    std::filesystem::path folder = std::filesystem::path(_SOURCE_DIRECTORY) / "tests" / "rvm";
    std::vector<std::filesystem::path> programs;
    for (auto const& entry: std::filesystem::directory_iterator(folder)) {
        if (entry.path().extension() == ".py") {
            programs.push_back(entry.path());
        }
    }
    std::sort(programs.begin(), programs.end());
    REQUIRE(programs.size() > 100);

    for (auto const& program: programs) {
        INFO(program.string());
        String code = read_file(program);

        // the ids of one parse of the program, sorted, and the number of nodes the parser made
        // and dropped (the literals of an implicit concatenation, Parser::parse_strings)
        auto parse_ids = [&]() {
            StringBuffer reader(code);
            Lexer        lex(reader);
            Parser       parser(lex);
            auto         mod = Unique<Module>(parser.parse_module());
            REQUIRE(!parser.has_errors());

            Array<Node*> nodes;
            collect_nodes(mod.get(), nodes);
            Array<uint32> ids;
            for (Node* node: nodes) {
                // every node of the tree has an id: unique, never 0
                REQUIRE(node->node_id() != 0);
                REQUIRE(std::find(ids.begin(), ids.end(), node->node_id()) == ids.end());
                ids.push_back(node->node_id());
            }
            std::sort(ids.begin(), ids.end());
            return std::make_pair(ids, parser.dropped_nodes());
        };

        auto [first, dropped] = parse_ids();
        REQUIRE(first.size() > 1);
        // the ids of a module start at 1 and are consecutive from 1 to the number of nodes it
        // made: the module parsed next is numbered from 1 again. The nodes the parser dropped
        // while it parsed (the literals merged into one by an implicit concatenation) took an id
        // of the module too, so the last id is above the number of nodes of the tree by exactly
        // the number of nodes dropped
        REQUIRE(first[0] == 1);
        REQUIRE(first.back() == uint32(first.size() + dropped));
        // parsing the same program again gives the same ids, and drops the same nodes
        auto [again, again_dropped] = parse_ids();
        REQUIRE(again == first);
        REQUIRE(again_dropped == dropped);
    }
}

// The ids are numbered per thread: two threads parsing at the same time each number their own
// module from 1, the ids never depend on what another thread does
TEST_CASE("Parser_NodeIds_Threads") {
    // the sequence of ids is per thread: the ids of a module do not depend on the modules the
    // other threads parse at the same time (a process wide counter would interleave them)
    String code = "def f(xs):\n    total: i32 = xs + 1\n    return [x for x in xs if x], {k: v}\n";

    // the ids of one parse of `code`, empty when it does not parse. It captures `code` by
    // reference: the threads only read it, and the test case outlives them
    auto parse_ids = [&]() {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        auto         mod = Unique<Module>(parser.parse_module());
        if (parser.has_errors()) {
            return Array<uint32>();
        }

        Array<Node*> nodes;
        collect_nodes(mod.get(), nodes);
        Array<uint32> ids;
        for (Node* node: nodes) {
            ids.push_back(node->node_id());
        }
        std::sort(ids.begin(), ids.end());
        return ids;
    };

    // the ids of a module parsed on this thread
    Array<uint32> single = parse_ids();
    REQUIRE(single.size() > 10);
    REQUIRE(single[0] == 1);

    // the workers do not use the Catch2 assertions: they are not thread safe. A worker counts
    // the parses whose ids differ from the ones of this thread, and the ones that did not parse
    std::atomic<int> bad{0};
    std::atomic<int> unparsed{0};
    auto             worker = [&]() {
        for (int i = 0; i < 200; i++) {
            Array<uint32> ids = parse_ids();
            if (ids.empty()) {
                unparsed++;
            } else if (ids != single) {
                bad++;
            }
        }
    };

    std::vector<std::thread> threads;
    for (int i = 0; i < 4; i++) {
        threads.emplace_back(worker);
    }
    for (std::thread& thread: threads) {
        thread.join();
    }
    REQUIRE(unparsed.load() == 0);
    REQUIRE(bad.load() == 0);
    // this thread is not disturbed either
    REQUIRE(parse_ids() == single);
}

// from imports: several names, *, relative paths, parentheses
TEST_CASE("Parser_ImportFrom") {
    REQUIRE(strip(parse_it("from m import a, b as c")) == "from m import a, b as c");
    REQUIRE(strip(parse_it("from m import *")) == "from m import *");
    REQUIRE(strip(parse_it("from . import x")) == "from . import x");
    REQUIRE(strip(parse_it("from ..pkg.mod import y")) == "from ..pkg.mod import y");
    REQUIRE(strip(parse_it("from ... import z")) == "from ... import z");
    REQUIRE(strip(parse_it("from m import (\n    a,\n    b,\n)")) == "from m import a, b");

    // an empty module is valid
    StringBuffer reader(String(""));
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());
}

// Comments inside brackets are kept (Comment::element): the elements of a call, a display, an
// import, the bases of a class and the parameters of a def are printed one per line, each
// comment after its element. The other comments inside brackets are comment lines before
// their statement. The printed code parses back to the same tree and prints the same
static void check_bracket_comments(String const& code, String const& expected, bool same_tree) {
    INFO(code);
    auto parse = [](String const& text, Module& mod) {
        StringBuffer reader(text);
        Lexer        lex(reader);
        Parser       parser(lex);
        parser.parse_to_module(&mod);
        return !parser.has_errors();
    };

    Module mod;
    REQUIRE(parse(code, mod));
    String printed = str(&mod);
    CHECK(strip(printed) == expected);

    Module mod2;
    REQUIRE(parse(printed, mod2));
    CHECK(str(&mod2) == printed);
    // the comment lines made of the comments of an expression are statements of their own
    if (same_tree) {
        CHECK(equal(&mod, &mod2));
    }
}

TEST_CASE("Parser_Comment_In_Brackets") {
    auto check = [](String const& code, String const& expected) {
        check_bracket_comments(code, expected, true);
    };
    check("print(1 # c\n)", "print(\n    1,  # c\n)");
    check("f(a,  # why\n  b)", "f(\n    a,  # why\n    b,\n)");
    check("[1, # a\n 2]", "[\n    1,  # a\n    2,\n]");
    check("x = {  # a\n    # b\n    1: 2,  # c\n    3: 4,\n}",
          "x = {  # a\n    # b\n    1: 2,  # c\n    3: 4,\n}");
    check("x = {1,  # a\n     2}", "x = {\n    1,  # a\n    2,\n}");
    check("x = {**a,  # a\n     'b': 2}", "x = {\n    **a,  # a\n    'b': 2,\n}");
    check("x = (  # a\n    1,\n)", "x = (  # a\n    1,\n)");
    check("x = (1,  # a\n     2)", "x = (\n    1,  # a\n    2,\n)");
    check("x = [  # a\n]", "x = [  # a\n]");
    check("x = {  # a\n}", "x = {  # a\n}");
    check("x = (  # a\n)", "x = (  # a\n)");
    // the order of the arguments is printed: positional, then keywords
    check("f(a,  # a\n  b=1,  # b\n  *c,  # c\n  **d)",
          "f(\n    a,  # a\n    *c,  # c\n    b=1,  # b\n    **d,\n)");
    check("f(a, b,  # b\n  c)", "f(\n    a,\n    b,  # b\n    c,\n)");
    check("f(\n    # first\n    a,\n)", "f(\n    # first\n    a,\n)");
    check("from m import (  # a\n    b,  # b\n    # c\n    d,\n)",
          "from m import (  # a\n    b,  # b\n    # c\n    d,\n)");
    check("def f(a,  # a\n      b=2,  # b\n      ):  # c\n    pass",
          "def f(\n    a,  # a\n    b=2,  # b\n):  # c\n    pass");
    check("def f(a, /,  # p\n      b, *,  # k\n      c):\n    pass",
          "def f(\n    a,\n    /,  # p\n    b,\n    *,  # k\n    c,\n):\n    pass");
    check("class C(  # a\n    B,\n):\n    pass", "class C(  # a\n    B,\n):\n    pass");
    check("class C(B,  # b\n        metaclass=M):\n    pass",
          "class C(\n    B,  # b\n    metaclass=M,\n):\n    pass");
    // nested brackets: the comment belongs to the innermost list, indented with it
    check("if a:\n    x = f(g(1,  # one\n          2), 3)",
          "if a:\n    x = f(g(\n        1,  # one\n        2,\n    ), 3)");
    check("x = [[1,  # a\n      2],  # b\n     3]",
          "x = [\n    [\n        1,  # a\n        2,\n    ],  # b\n    3,\n]");
    // a tuple with comments keeps its parentheses
    check("for x in (1,  # a\n          2):\n    pass",
          "for x in (\n    1,  # a\n    2,\n):\n    pass");

    auto line = [](String const& code, String const& expected) {
        check_bracket_comments(code, expected, false);
    };
    // inside an expression, a subscript, a comprehension: comment lines before the statement
    line("x = (a +  # a\n     b)\ny = 1", "# a\nx = a + b\ny = 1");
    line("x[  # a\n    1:  # b\n    2]", "# a\n# b\nx[1:2]");
    line("[i  # a\n for i in y  # b\n if i]", "# a\n# b\n[i for i in y if i]");
    line("def f():\n    return (a  # a\n    )", "def f():\n    # a\n    return a");
    // the comments of the header of a compound statement start its body
    line("if (a and  # a\n        b):\n    pass", "if a and b:\n    # a\n    pass");
    line("if (a  # a\n): pass", "# a\nif a:\n    pass");
}

// The printer keeps the parentheses the grammar needs around yield, await, :=, lambda,
// starred and conditional expressions (the printed code parses back to the same tree)
TEST_CASE("Parser_Print_Parentheses") {
    auto check = [](String const& code, String const& expected) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(expected));

        String reprinted;
        REQUIRE(reparse(printed, reprinted));
        CHECK(reprinted == printed);
    };
    auto same = [&](String const& code) { check(code, code); };

    // yield is bare only as a statement or an assigned value
    same("def g():\n    yield\n    yield 1, 2\n    yield from g()\n    x = yield\n"
         "    x = y = yield 1, 2\n    x += yield\n    x: int = yield from g()\n");
    same("def g():\n    f((yield))\n    f((yield 1), a=(yield from x))\n    return (yield)\n"
         "    x = a + (yield)\n    x = (yield).a\n    x = (yield)[0]\n    x = not (yield)\n"
         "    x = (yield) if a else b\n    x = lambda: (yield)\n    x = {(yield): (yield)}\n"
         "    x = (yield),\n    x = f\"{(yield)}\"\n    for x in (yield):\n        pass\n");

    // await takes a primary
    same("async def h():\n    x = await (a + b)\n    x = await (lambda: 1)\n"
         "    x = await x ** 2\n    x = -await x\n    x = (await x).a\n    x = await (yield)\n");
    check("async def h():\n    x = (await x) ** 2\n", "async def h():\n    x = await x ** 2\n");
    // and binds tighter than the binary operators
    check("async def h():\n    x = (await x) + -(await y).a * 2\n",
          "async def h():\n    x = await x + -(await y).a * 2\n");

    // := is bare only as a call argument and an if / while test
    same("x = (a := 1)\n");
    same("(a := 1)\n");
    same("f(a := 1)\nf(b, a := 1)\nf(a=(x := 1))\nf(**(x := 1))\n");
    same("if a := 1:\n    pass\nelif b := 2:\n    pass\n");
    same("while (x := f()) > 1:\n    pass\n");
    same("x = [y for y in z if (w := y)]\nx = lambda: (y := 1)\nx = (y := 1), 2\nx = (y := (1, 2))\n");
    same("x = f\"{(y := 3)} {(lambda: 1)}\"\n");

    // the operand of a star is an `|` expression
    check("f(*a or b)\n", "f(*(a or b))\n");
    check("f(*a if b else c)\n", "f(*(a if b else c))\n");
    same("x = [*a, *(b or c), *await d]\nx = {**(a or b), **c}\nf(**a or b)\n");

    // lambda and conditional expressions
    same("f(lambda: 1)\nf((lambda: 1)())\nx = (lambda: 1) if a else b\nx = a if b else (lambda: 1)\n");
    same("x = lambda a: a\nx = lambda a, b=1, *c, d, **e: a\nx = lambda *, a: a\nx = lambda a, /: a\n"
         "x = lambda *a: a\nx = lambda **a: a\nx = lambda: lambda: 1\n");
    check("x = lambda : 1\n", "x = lambda: 1\n");
    same("x = (a if b else c) if d else e\nx = a if (b if c else d) else e\nf(a if b else c)\n");
    same("f((x for x in y))\nf((x for x in y), 1)\n");

    // an attribute of an int literal: `5.real` lexes as the float `5.` followed by a name
    same("x = (5).real\nx = (1_000).imag\nx = (5).to_bytes(2, 'big')\n");
    check("x = 5 .real\n", "x = (5).real\n");
    same("x = 5.0.real\nx = 1e5.real\nx = 0x10.real\nx = 5j.imag\nx = True.real\nx = 'a'.upper()\n");
    same("x = (-5).real\n");

    // a tuple is bare only where python accepts it: the element of a comprehension, the
    // bounds of a slice and a lambda body keep their parentheses
    same("x = [(lambda: x, lambda v: v) for x in y]\nx = {(a, b) for c in d}\n"
         "x = ((a, b) for c in d)\nx = {(a, b): (c, d) for e in f}\nx = [(*a, b) for c in d]\n"
         "x = [((a, b),) for c in d]\nx = lambda: ((a, b) for c in d)\n"
         "x = lambda: [(a, b) for c in d]\nx = lambda: (a, b)\n");
    same("def g():\n    return [(a, b) for c in d]\n    return x[(1, 2):3]\n"
         "    return [[(a, b) for c in d] for e in f]\n");
    same("x = a[(1, 2):3]\nx = a[1:(2, 3)]\nx = a[1:2:(3, 4)]\nx = a[(1, 2):3, 4]\n"
         "x = a[1, 2]\nx = a[(1, 2), 3]\nx = a[*b, c]\nx = a[[(b, c) for d in e]]\n"
         "x = 1 ** x[(1, 2):3]\nx = f'{x[(1, 2):3]}'\n");
    same("def g():\n    return *a, b\n    yield *a, b\n    x = yield a, b\n");
    same("for a, (b, c) in d:\n    pass\nfor a in *b, c:\n    pass\n"
         "x = (a, b) if (c, d) else (e, f)\nx = (a, b).c\nx = (a, b)[0]\nx = -(a, b)\n");
    same("x = lambda a=(1, 2): a\n");
    same("def h(a=(1, 2), *, b=(3, 4)):\n    pass\n");
    // the iterable and the conditions of a comprehension are `or` expressions
    same("x = [i for i in (a, b) if (c, d)]\nx = [i for i in (lambda: a) if (lambda: b)]\n"
         "x = [i for i in (a if b else c) if (d if e else f)]\n");
    // a lambda with defaults in a subscript, a conditional expression in the brackets of
    // the iterable of a comprehension
    same("x = z[lambda a=1: a]\nx = z[lambda a=(1, 2): a:1]\nx = z[lambda: 1:2]\n");
    same("x = [i for i in f(a if b else c)]\nx = [i for i in j if [a if b else c]]\n"
         "x = {k: v for (k, v) in (a if b else c)}\n");
}

// the type parameters of functions and classes (PEP 695)
TEST_CASE("Parser_TypeParams") {
    auto same = [](String const& code) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    };
    auto fails = [](String const& code) {
        String printed;
        INFO(code);
        CHECK(!reparse(code, printed));
    };

    same("def f[T](x: T) -> T:\n    return x\n");
    same("def f[T: int, U: (int, str), *Ts, **P](*args: Ts, **kwargs: P):\n    pass\n");
    same("async def f[T]():\n    pass\n");
    same("@deco\ndef f[T]():\n    pass\n");
    same("class C[T]:\n    pass\n");
    same("class C[T](Base, metaclass=M):\n    x: T\n");
    same("class C[K, V](dict[K, V]):\n    def get[D](self, k: K, d: D) -> V | D:\n        pass\n");
    same("def f[T: list[int]]():\n    pass\n");

    // a trailing comma in the parameters, empty bases
    String printed;
    REQUIRE(reparse("class C[T]():\n    pass\n", printed));
    CHECK(strip(printed) == "class C[T]:\n    pass");
    REQUIRE(reparse("def f[T,]():\n    pass\n", printed));
    CHECK(strip(printed) == "def f[T]():\n    pass");
    REQUIRE(reparse("class C[T, U,]:\n    pass\n", printed));
    CHECK(strip(printed) == "class C[T, U]:\n    pass");

    // the AST keeps them
    {
        String       code = "def f[T, *Ts](): pass\nclass C[U: int]: pass\n";
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        FunctionDef* f = cast<FunctionDef>(mod.body[0]);
        ClassDef*    c = cast<ClassDef>(mod.body[1]);
        REQUIRE(f != nullptr);
        REQUIRE(c != nullptr);
        REQUIRE(f->type_params.size() == 2);
        CHECK(f->type_params[0].name == StringRef("T"));
        CHECK(f->type_params[1].kind == TypeParam::TypeVarTuple);
        REQUIRE(c->type_params.size() == 1);
        CHECK(c->type_params[0].bound != nullptr);
    }

    fails("def f[]():\n    pass\n");
    fails("class C[]:\n    pass\n");
    fails("def f[T]:\n    pass\n");
    fails("def f[*Ts: int]():\n    pass\n");
    fails("def f[T: (yield)]():\n    pass\n");
    fails("class C[T: (x := 1)]:\n    pass\n");
    fails("def f[1]():\n    pass\n");
}

// try: ... except* E: ... (PEP 654): every handler of the try is a star handler or none is
TEST_CASE("Parser_TryStar") {
    auto same = [](String const& code) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    };
    auto fails = [](String const& code, String const& message) {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        try {
            parser.parse_to_module(&mod);
        } catch (SyntaxError const&) {}
        INFO(code);
        REQUIRE(parser.has_errors());
        StringStream ss;
        parser.show_diagnostics(ss);
        INFO(ss.str());
        CHECK(ss.str().find(message) != String::npos);
    };

    same("try:\n    pass\nexcept* ValueError:\n    pass\n");
    same("try:\n    pass\nexcept* (ValueError, TypeError) as e:\n    pass\nexcept* OSError:\n    pass\n"
         "else:\n    pass\nfinally:\n    pass\n");

    // `except *E` is `except* E`, not a starred type
    String printed;
    REQUIRE(reparse("try:\n    pass\nexcept *ValueError:\n    pass\n", printed));
    CHECK(strip(printed) == "try:\n    pass\nexcept* ValueError:\n    pass");

    // the AST: a flag on Try (python's TryStar), the handler type is the class
    {
        String       code = "try:\n    pass\nexcept* E as e:\n    pass\ntry:\n    pass\nexcept E:\n    pass\n";
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        Try* star  = cast<Try>(mod.body[0]);
        Try* plain = cast<Try>(mod.body[1]);
        REQUIRE(star != nullptr);
        REQUIRE(plain != nullptr);
        CHECK(star->is_star);
        CHECK(!plain->is_star);
        REQUIRE(star->handlers.size() == 1);
        CHECK(cast<Name>(star->handlers[0].type.value()) != nullptr);
        CHECK(star->handlers[0].name.value() == StringRef("e"));
    }

    String const mixed = "cannot have both 'except' and 'except*' on the same 'try'";
    fails("try:\n    pass\nexcept ValueError:\n    pass\nexcept* TypeError:\n    pass\n", mixed);
    fails("try:\n    pass\nexcept* TypeError:\n    pass\nexcept ValueError:\n    pass\n", mixed);
    fails("try:\n    pass\nexcept* TypeError:\n    pass\nexcept:\n    pass\n", mixed);
    fails("try:\n    pass\nexcept* :\n    pass\n", "expected one or more exception types");
}

// a comment line at the end of a block stays in the block when it is indented like it,
// otherwise it is printed before the next statement, at its indentation
TEST_CASE("Parser_Comment_End_Of_Block") {
    auto check = [](String const& code, String const& expected) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(drop_blank_lines(printed) == drop_blank_lines(expected));

        // printing is stable
        String reprinted;
        REQUIRE(reparse(printed, reprinted));
        CHECK(reprinted == printed);
    };

    String methods = "class C:\n"
                     "    def a(self):\n"
                     "        x = 1\n"
                     "    # before b\n"
                     "    def b(self):\n"
                     "        pass\n";

    // between two methods, at the indentation of the methods
    check("class C:\n    def a(self):\n        x = 1\n\n    # before b\n\n    def b(self):\n        pass\n",
          methods);
    // at the indentation of the class: printed at the indentation of the next method
    check("class C:\n    def a(self):\n        x = 1\n\n# before b\n\n    def b(self):\n        pass\n",
          methods);
    // at the indentation of the body of the method: stays in it
    check("class C:\n    def a(self):\n        x = 1\n\n        # end of a\n\n    def b(self):\n        pass\n",
          "class C:\n    def a(self):\n        x = 1\n        # end of a\n    def b(self):\n        pass\n");
    // both
    check("class C:\n    def a(self):\n        x = 1\n        # end of a\n    # before b\n    def b(self):\n        pass\n",
          "class C:\n    def a(self):\n        x = 1\n        # end of a\n    # before b\n    def b(self):\n        pass\n");
    // closing two blocks at once
    check("def f():\n    if a:\n        x = 1\n        # end of if\n    # end of f\n# before g\ndef g():\n    pass\n",
          "def f():\n    if a:\n        x = 1\n        # end of if\n    # end of f\n# before g\ndef g():\n    pass\n");
    // before an else
    check("if a:\n    x = 1\n    # end of if\nelse:\n    y = 2\n",
          "if a:\n    x = 1\n    # end of if\nelse:\n    y = 2\n");
}

// the `/` and `*` separators of the positional only and keyword only arguments
TEST_CASE("Parser_Print_Argument_Separators") {
    auto same = [](String const& code) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    };

    same("def f(a, *, c=1):\n    pass\n");
    same("def f(*, a):\n    pass\n");
    same("def f(*, a, b=2, **kw):\n    pass\n");
    same("def f(a, /):\n    pass\n");
    same("def f(a, b=1, /):\n    pass\n");
    same("def f(a, /, b, *, c):\n    pass\n");
    same("def f(a, /, *, c):\n    pass\n");
    same("def f(a, /, *args, b, **kw):\n    pass\n");
    same("def f(a, /, **kw):\n    pass\n");
    same("def f(a: int, *, c: int = 1) -> int:\n    pass\n");
    same("x = lambda a, *, c: 0\n");
    same("x = lambda *, a=1: 0\n");
    same("x = lambda a, /: 0\n");
    same("x = lambda a, /, b, *, c: 0\n");

    // the AST: c is a keyword only argument
    String       code = "def f(a, *, c=1): pass\n";
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;
    parser.parse_to_module(&mod);
    REQUIRE(!parser.has_errors());
    FunctionDef* fun = cast<FunctionDef>(mod.body[0]);
    REQUIRE(fun != nullptr);
    CHECK(fun->args.args.size() == 1);
    CHECK(!fun->args.vararg.has_value());
    CHECK(fun->args.kwonlyargs.size() == 1);
    CHECK(fun->args.kw_defaults.size() == 1);
}

// a[1,], a[*b], a[1:2, 3]: the subscript is a tuple, printing it parses back to the same AST
TEST_CASE("Parser_Subscript_Tuple") {
    // the kind of the slice and the number of elements of the tuple (-1: not a tuple)
    auto check = [](String const& code, String const& expected, NodeKind kind, int elts) {
        INFO(code);
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        REQUIRE(mod.body.size() == 1);

        Expr*      expr = cast<Expr>(mod.body[0]);
        REQUIRE(expr != nullptr);
        Subscript* sub = cast<Subscript>(expr->value);
        REQUIRE(sub != nullptr);
        CHECK(sub->slice->kind == kind);
        if (TupleExpr* tuple = cast<TupleExpr>(sub->slice)) {
            CHECK(int(tuple->elts.size()) == elts);
        }

        String printed = str(&mod);
        CHECK(strip(printed) == expected);

        // the printed code is the same AST
        StringBuffer reader2(printed);
        Lexer        lex2(reader2);
        Parser       parser2(lex2);
        Module       mod2;
        parser2.parse_to_module(&mod2);
        REQUIRE(!parser2.has_errors());
        CHECK(equal(&mod, &mod2));
    };

    check("d[1]\n", "d[1]", NodeKind::Constant, -1);
    check("d[1,]\n", "d[1,]", NodeKind::TupleExpr, 1);
    check("d[(1,)]\n", "d[1,]", NodeKind::TupleExpr, 1);
    check("d[(1)]\n", "d[1]", NodeKind::Constant, -1);
    check("d[1, 2]\n", "d[1, 2]", NodeKind::TupleExpr, 2);
    check("d[1, 2,]\n", "d[1, 2]", NodeKind::TupleExpr, 2);
    check("d[(1, 2), 3]\n", "d[(1, 2), 3]", NodeKind::TupleExpr, 2);
    check("d[()]\n", "d[()]", NodeKind::TupleExpr, 0);
    check("list[int,]\n", "list[int,]", NodeKind::TupleExpr, 1);
    check("a[*b]\n", "a[*b,]", NodeKind::TupleExpr, 1);
    check("a[*b,]\n", "a[*b,]", NodeKind::TupleExpr, 1);
    check("a[(*b,)]\n", "a[*b,]", NodeKind::TupleExpr, 1);
    check("a[*b, 1]\n", "a[*b, 1]", NodeKind::TupleExpr, 2);
    check("a[1, *b]\n", "a[1, *b]", NodeKind::TupleExpr, 2);
    check("a[1:2]\n", "a[1:2]", NodeKind::Slice, -1);
    check("a[1:2,]\n", "a[1:2,]", NodeKind::TupleExpr, 1);
    check("a[1:2, 3]\n", "a[1:2, 3]", NodeKind::TupleExpr, 2);
    check("a[:, ::2]\n", "a[:, ::2]", NodeKind::TupleExpr, 2);
    check("a[1:2:3, *b, 4]\n", "a[1:2:3, *b, 4]", NodeKind::TupleExpr, 3);

    // the tuple spans its elements (python: col_offset 2, end_col_offset 6)
    {
        String       code = "d[1, 2]\n";
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        parser.parse_to_module(&mod);
        REQUIRE(!parser.has_errors());
        TupleExpr* tuple = cast<TupleExpr>(cast<Subscript>(cast<Expr>(mod.body[0])->value)->slice);
        REQUIRE(tuple != nullptr);
        CHECK(tuple->col_offset == 2);
        CHECK(tuple->end_col_offset.value() == 6);
    }

    // targets
    String printed;
    REQUIRE(reparse("d[1,] = 2\ndel d[*a]\nd[1, 2,] += 1\nx: d[int,] = 1\n", printed));
    CHECK(strip(printed) == "d[1,] = 2\ndel d[*a,]\nd[1, 2] += 1\nx: d[int,] = 1");

    CHECK(parse_fails("d[,]\n"));
    CHECK(parse_fails("d[1,,]\n"));
    CHECK(parse_fails("d[]\n"));
}

// the type statement (PEP 695): `type` is a soft keyword
TEST_CASE("Parser_TypeAlias") {
    auto same = [](String const& code) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    };
    auto fails = [](String const& code) {
        String printed;
        INFO(code);
        CHECK(!reparse(code, printed));
    };

    same("type X = int\n");
    same("type X = int | None\n");
    same("type X = (int, str)\n");
    same("type X = lambda: 1\n");
    same("type X = list[X]\n");
    same("type X[T] = list[T]\n");
    same("type X[T, *Ts, **P] = dict[T, P]\n");
    same("type X[T: int, U: (int, str)] = dict[T, U]\n");
    same("def f():\n    type X = int\n    return X\n");
    same("class C:\n    type X = int\n");
    same("if a:\n    type X = int\n");

    // a trailing comma in the parameters
    String printed;
    REQUIRE(reparse("type X[T,] = T\n", printed));
    CHECK(strip(printed) == "type X[T] = T");

    // `type` as a name
    same("type = 1\n");
    same("type += 1\n");
    same("type, x = 1, 2\n");
    same("type: int = 1\n");
    same("x = type(1)\n");
    same("type(1)\n");
    same("type.mro(int)\n");
    same("type[int]\n");
    same("del type\n");
    same("def f(type):\n    return type\n");
    same("x = [type for type in y]\n");

    fails("type X[] = int\n");
    fails("type X = a, b\n");
    fails("type X\n");
    fails("type X[*Ts: int] = int\n");
    fails("type X = yield 1\n");
    fails("type X = (y := 1)\n");
    fails("type X[T] int\n");
}

// The syntax errors of the parser carry python's message (python 3.12)
TEST_CASE("Parser_Python_Messages") {
    auto message = [](String const& code) -> String {
        StringBuffer reader(code);
        Lexer        lex(reader);
        Parser       parser(lex);
        Module       mod;
        try {
            parser.parse_to_module(&mod);
        } catch (SyntaxError const&) {}
        StringStream ss;
        parser.show_diagnostics(ss);
        String out   = ss.str();
        auto   start = out.find("SyntaxError: ");
        if (start == String::npos) {
            return "<no error>";
        }
        auto end = out.find('\n', start);
        return out.substr(start + 13, end == String::npos ? String::npos : end - start - 13);
    };
    auto same = [](String const& code) {
        String printed;
        INFO(code);
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == strip(code));
    };

    // `not x` binds looser than the comparisons and the arithmetic operators
    CHECK(message("1 is not not 2\n") == "invalid syntax");
    CHECK(message("x = 1 + not 2\n") == "invalid syntax");
    CHECK(message("x = -not 2\n") == "invalid syntax");
    CHECK(message("x = a < not b\n") == "invalid syntax");
    CHECK(message("x = a ** not b\n") == "invalid syntax");
    same("x = a and not b\n");
    same("x = not not a\n");
    same("x = not a == b\n");
    same("x = a is not b\n");
    same("x = a not in b\n");

    // the invalid targets are reported by sema (cannot assign to function call, assignment to
    // yield expression not possible), the parser accepts any expression
    same("with a as f():\n    pass\n");
    same("with a as b.c, d as e[0]:\n    pass\n");
    same("with a as [b, *c]:\n    pass\n");
    String printed;
    REQUIRE(reparse("def f():\n    x = yield = 1\n", printed));
    CHECK(strip(printed) == "def f():\n    x = (yield) = 1");

    // the value of a type alias, the bound of a type parameter: at any depth
    CHECK(message("type X = await y\n") == "await expression cannot be used within a type alias");
    CHECK(message("type X = [(yield)]\n") == "yield expression cannot be used within a type alias");
    CHECK(message("type X = [await y]\n") == "await expression cannot be used within a type alias");
    CHECK(message("type X = f(a := 1)\n") == "named expression cannot be used within a type alias");
    CHECK(message("type X = (x for x in (yield))\n") == "yield expression cannot be used within a type alias");
    CHECK(message("type X = lambda a=(yield): 1\n") == "yield expression cannot be used within a type alias");
    CHECK(message("type X = [(yield) for x in y]\n") == "'yield' inside list comprehension");
    CHECK(message("type X = {k: (yield) for k in y}\n") == "'yield' inside dict comprehension");
    CHECK(message("type X = [x for x in y if (yield)]\n") == "'yield' inside list comprehension");
    CHECK(message("type X = [(a := 1) for x in y]\n") ==
          "assignment expression within a comprehension cannot be used in a type alias");
    CHECK(message("type X = [await x for x in y]\n") ==
          "asynchronous comprehension outside of an asynchronous function");
    CHECK(message("type X = [x async for x in y]\n") ==
          "asynchronous comprehension outside of an asynchronous function");
    CHECK(message("type X[T: [(yield)]] = int\n") == "yield expression cannot be used within a TypeVar bound");
    CHECK(message("type X[T: [await x]] = int\n") == "await expression cannot be used within a TypeVar bound");
    CHECK(message("def f[T: [(a := 1)]](): pass\n") == "named expression cannot be used within a TypeVar bound");
    CHECK(message("class C[T: [(a := 1) for x in y]]: pass\n") ==
          "assignment expression within a comprehension cannot be used in a TypeVar bound");
    // the annotations of a generic function, the bases and keywords of a generic class
    CHECK(message("def f[T](x: (y := 1)): pass\n") == "named expression cannot be used within the definition of a generic");
    CHECK(message("def f[T]() -> (yield): pass\n") == "yield expression cannot be used within the definition of a generic");
    CHECK(message("async def g():\n    def f[T](*x: await y): pass\n") ==
          "await expression cannot be used within the definition of a generic");
    CHECK(message("def f[T](x: [(y := 1) for z in w]): pass\n") ==
          "assignment expression within a comprehension cannot be used within the definition of a generic");
    CHECK(message("class C[T](x=(y := 1)): pass\n") == "named expression cannot be used within the definition of a generic");
    CHECK(message("class C[T](*(y := 1)): pass\n") == "named expression cannot be used within the definition of a generic");
    // the defaults and the decorators are evaluated by the enclosing scope
    same("def f[T](x=(y := 1)):\n    pass\n");
    same("def f(x: (y := 1)):\n    pass\n");
    // a lambda is a function of its own
    same("type X = lambda: (yield)\n");
    same("type X[T: lambda: (yield)] = int\n");
    // PEP 695 defaults are python 3.13 (3.12: invalid syntax)
    CHECK(message("type X[T = int] = int\n") != "<no error>");
}

// the location of the errors of the annotation scope: the caret is under the expression that
// holds the forbidden one (the value of a type alias, the bound of a type parameter, the
// annotations of a generic), not at the end of the statement
TEST_CASE("Parser_AnnotationScope_Location") {
    // the text of the report, and the line of its header (`File "...", line N, in <module>`)
    auto printed = [](String const& code) -> std::pair<String, int> {
        String  text(code);
        StringBuffer reader(text, String("snippet.ly"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        StringStream ss;
        parser.show_diagnostics(ss);
        String out = ss.str();
        delete mod;
        REQUIRE(parser.has_errors());

        // the line of the header, the one of the source line it prints
        String::size_type at = out.find(", line ");
        REQUIRE(at != String::npos);
        String::size_type digits = at + 7;
        int               line   = 0;
        for (String::size_type i = digits;; i++) {
            REQUIRE(i < out.size());
            char const c = out[i];
            if (c < '0' || c > '9') {
                REQUIRE(i > digits);
                REQUIRE(c == ',');
                break;
            }
            line = line * 10 + (c - '0');
        }
        return {out, line};
    };
    // the record of the diagnostic: what `lython lint --json` and `lython lsp` report
    auto record = [](String const& code) -> DiagnosticRange {
        String  text(code);
        StringBuffer reader(text, String("snippet.ly"));
        Lexer        lex(reader);
        Parser       parser(lex);
        Module*      mod = parser.parse_module();
        Array<Diagnostic> diagnostics = parser.diagnostics();
        delete mod;
        REQUIRE(diagnostics.size() == 1);
        return diagnostics[0].range;
    };
    // the caret of the report is under the record of the diagnostic: the report indents its
    // source line by one space (`    |x = ...`), so the caret is one column to the right of the
    // column the record reports
    auto under = [&printed, &record](String const& code, int line, int col, int end_col) {
        String          report = printed(code).first;
        DiagnosticRange range  = record(code);
        INFO(report);
        CHECK(range.lineno == line);
        CHECK(range.col_offset == col);
        CHECK(range.end_col_offset == end_col);
        String::size_type mark = report.find("\n    |");
        REQUIRE(mark != String::npos);
        // the caret line: the one after the source line, the `^` under the column of the record
        String::size_type caret = report.find('\n', mark + 5) + 6;
        REQUIRE(caret < report.size());
        CHECK(report[caret + col] == '^');
    };

    // the value of a type alias: the `await` expression itself, not the statement it is in
    under("type X = await y\n", 1, 9, 16);
    under("type X = f(a := 1)\n", 1, 11, 12);
    under("type X = [(yield)]\n", 1, 11, 16);
    // the bound of a type parameter: the expression of the bound
    under("type X[T: [await x]] = int\n", 1, 11, 18);
    under("def f[T: [(a := 1)]](): pass\n", 1, 11, 12);
    // the annotations of a generic definition: the target of the `:=`
    under("def f[T](x: (y := 1)): pass\n", 1, 13, 14);
    under("class C[T](x=(y := 1)): pass\n", 1, 14, 15);

    // the offender of the second line: the report prints its line, its header names it too
    {
        String const code = "type X = [\n  (yield)\n]\n";
        auto         out  = printed(code);
        // the source line of the offender and the caret under `(yield)`, after their `    |` prefix
        CHECK(out.first.find("\n    |  (yield)\n") != String::npos);
        CHECK(out.first.find("\n    |   ^^^^^\n") != String::npos);
        DiagnosticRange range = record(code);
        CHECK(range.lineno == 2);
        CHECK(range.col_offset == 3);
        CHECK(range.end_col_offset == 8);
        CHECK(out.second == 2);
    }

    // an offender that spans several lines has no single caret: the error stays where the parser
    // stopped, the caret of the token it received (`)` of the last line), not under the offender
    {
        String const    code = "type X = (await\n  y)\n";
        DiagnosticRange range = record(code);
        CHECK(range.lineno == 2);
        CHECK(range.col_offset == 4);
        CHECK(range.end_col_offset == -1);
        auto out = printed(code);
        // the source line of the line the parser stopped on, the caret under its `)`
        CHECK(out.first.find("\n    |  y)\n") != String::npos);
        CHECK(out.first.find("\n    |    ^\n") != String::npos);
        CHECK(out.second == 2);
    }
}

TEST_CASE("Parser_Ext_IfExp") { REQUIRE(parse_it("d = if a: b else c") == "d = b if a else c"); }

// The parser does not keep blank lines, the printer decides where to put them
String drop_blank_lines(String const& code) {
    StringStream ss;
    bool         first = true;
    for (auto& line: split('\n', code)) {
        if (strip(line).empty()) {
            continue;
        }
        if (!first) {
            ss << "\n";
        }
        ss << line;
        first = false;
    }
    return ss.str();
}

void show_kwdebug(
    String const& name, int j, int i, String const& code, Array<Token> const& tokens, Module* mod) {
    std::cout << "\n=========Module: " << name << " x " << j << " x " << i << "\n";
    std::cout << code;
    std::cout << "\n=======\n";
    for (auto& tok: tokens) {
        tok.print(std::cout);
    }
    std::cout << "\n=======\n";
    if (mod) {
        auto dumps = str(mod);
        std::cout << "\n=======\n";
        std::cout << dumps;
        std::cout << "\n==========\n";
    }
}

// Parse `code`, returns false if the parser reported an error
bool reparse(String const& code, String& printed) {
    StringBuffer reader(code);
    Lexer        lex(reader);
    Parser       parser(lex);
    Module       mod;

    try {
        parser.parse_to_module(&mod);
    } catch (SyntaxError const&) {
        return false;
    }
    if (parser.has_errors()) {
        return false;
    }
    printed = str(&mod);
    return true;
}

// Runs code through the parser but remove some tokens.
//
// A truncated token stream is often still valid python (the cut happened on a statement
// boundary), so instead of listing the expected outcome of every cut we check that:
//
//  * the parser does not crash: it either reports a SyntaxError or builds a module
//  * an accepted prefix prints as valid code: re-parsing the output succeeds
//    and prints the same thing
//
void run_partial(String const& name, int j, TestCase const& test) {
    StringBuffer reader(test.code);
    Lexer        lex(reader);
    Array<Token> toks = lex.extract_token();

    for (int i = 1; i < toks.size() - 1; i++) {
        Array<Token> tokens(std::begin(toks), std::begin(toks) + i);
        ReplayLexer  lexer(tokens);
        Parser       parser(lexer);
        Module       mod;

        bool accepted = false;
        try {
            parser.parse_to_module(&mod);
            accepted = !parser.has_errors();
        } catch (SyntaxError const&) {
            accepted = false;
        }

        if (!accepted) {
            continue;
        }

        String printed = str(&mod);
        String reprinted;
        bool   valid = reparse(printed, reprinted);

        if (!valid || reprinted != printed) {
            show_kwdebug(name, j, i, test.code, tokens, &mod);
        }

        INFO(name << " case " << j << " truncated at token " << i << "\n" << printed);
        CHECK(valid);
        CHECK(drop_blank_lines(reprinted) == drop_blank_lines(printed));
    }
}

void run_partials(String const& name, Array<TestCase> cases) {
    kwinfo(outlog(), "Testing {}", name);
    for (int i = 0; i < cases.size(); i++) {
        auto& c = cases[i];
        run_partial(name, i, c);
        kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");
    }
}

using Transformer = std::function<String(String const& code)>;


String identity(String const& code) { return code; }

// insert comments at the end of each lines
String insert_comment(String const& code) {
    auto lines = split('\n', code);

    // code ends with a newline; do not comment the empty fragment after it
    if (!lines.empty() && lines.back().empty()) {
        lines.pop_back();
    }

    int          i = 1;
    StringStream ss;

    // a comment on a blank line is indented like the next statement (the printer writes it
    // before that statement, at its indentation)
    auto next_indent = [&](std::size_t k) -> String {
        for (; k < lines.size(); k++) {
            if (!lines[k].empty()) {
                std::size_t n = lines[k].find_first_not_of(' ');
                return String(n == String::npos ? 0 : n, ' ');
            }
        }
        return String();
    };

    ss << "# c0 another tok\n";
    for (std::size_t k = 0; k < lines.size(); k++) {
        auto& line = lines[k];
        ss << line;

        if (line.size() > 0) {
            ss << "  ";
        } else {
            ss << next_indent(k + 1);
        }

        ss << "# c" << i << " another tok\n";
        i += 1;
    }

    return ss.str();
}

struct FormatException {
    String name;
    int    i;
    String format;
    bool   operator==(FormatException const& v) const { return name == v.name && i == v.i; }
};

// `;` separated statements are a list of statements in their block, printed one per line
Array<FormatException> success_exceptions = {
    {"Inline", 0, "a = 2\nb = c\nd = e\n"},
    {"Inline", 1, "def fun(a: i32) -> i32:\n    a += 1\n    return a\n"},
};

Array<FormatException> fmt_exceptions = {
    {"Inline", 0, "# c0 another tok\na = 2\nb = c\nd = e  # c1 another tok\n"},
    {"Inline",
     1,
     "# c0 another tok\n"
     "def fun(a: i32) -> i32:  # c1 another tok\n"
     "    a += 1\n"
     "    return a  # c2 another tok\n"},
};

String const* get_exception(Array<FormatException> const& exceptions, FormatException const& v) {
    for (auto& entry: exceptions) {
        if (entry == v) {
            return &entry.format;
        }
    }
    return nullptr;
}

void run_testcase(String const&                 name,
                  Array<TestCase>               cases,
                  Transformer                   Transformer = identity,
                  Array<FormatException> const& exceptions  = Array<FormatException>()) {
    int i = 0;

    for (auto& c: cases) {
        String const* fmt = get_exception(exceptions, FormatException{name, i});
        kwinfo(outlog(), ">>>>>>>>>>>>>>>>>>>>>>>> Start");
        kwinfo(outlog(), "Testing {} - {}", name, i);
        i += 1;

        if (c.code.empty()) {
            continue;
        }

        String new_code = Transformer(c.code);

        String parsed   = drop_blank_lines(parse_it(new_code));
        String original = drop_blank_lines(new_code);
        bool   equal    = parsed == original;

        if (!equal) {
            kwerror(outlog(), "\n`{}`\n`{}`", parsed, original);
        }

        if (fmt != nullptr) {
            original = drop_blank_lines(*fmt);
        }

        INFO(name << " case " << (i - 1));
        CHECK(parsed == original);
        kwinfo(outlog(), "<<<<<<<<<<<<<<<<<<<<<<<< DONE");
    }
}

#define GENTEST(name)                                                                      \
    TEMPLATE_TEST_CASE("Parser_Success_" #name, #name, name) {                             \
        auto cases = get_test_cases("cases", #name);\
        run_testcase(str(nodekind<TestType>()), cases, identity, success_exceptions);     \
    }                                                                                      \
    TEMPLATE_TEST_CASE("Parser_Comment_" #name, #name, name) {                             \
       auto cases = get_test_cases("cases", #name);\
        run_testcase(                                                                      \
            str(nodekind<TestType>()), cases, insert_comment, fmt_exceptions); \
    }                                                                                      \
    TEMPLATE_TEST_CASE("Parser_Failure_" #name, #name, name) {                             \
        auto cases = get_test_cases("cases", #name);\
        run_partials(str(nodekind<TestType>()), cases);                        \
    }

#define X(name, _)
#define SSECTION(name)
#define EXPR(name, _) GENTEST(name)
#define STMT(name, _) GENTEST(name)
#define MOD(name, _)
#define MATCH(name, _)
#define VM(n, m)

NODEKIND_ENUM(X, SSECTION, EXPR, STMT, MOD, MATCH, VM)

#undef X
#undef SSECTION
#undef EXPR
#undef STMT
#undef MOD
#undef MATCH
#undef VM

#undef GENTEST

// Test pyramid: the parser runs every input of the later stages
// (all the case files, not only the ones named after a node kind, and the rvm programs)
TEST_CASE("Parser_Pipeline_Inputs") {
    for (PipelineInput const& input: pipeline_inputs()) {
        INFO(input.name << "\n" << input.code);

        String printed;
        bool   parsed = reparse(input.code, printed);
        CHECK(parsed);
        if (!parsed) {
            continue;
        }

        // the printed code is valid and stable
        String reprinted;
        INFO("printed:\n" << printed);
        CHECK(reparse(printed, reprinted));
        CHECK(drop_blank_lines(reprinted) == drop_blank_lines(printed));
    }
}

// A comment line after an import or an inline body is a statement of its own, not the inline
// comment of the statement (they ate their newline, then took the comment line as their own)
TEST_CASE("Parser_CommentLineAfterStatement") {
    auto check = [](String const& code, String const& expected) {
        String printed;
        REQUIRE(reparse(code, printed));
        CHECK(strip(printed) == expected);
        String reprinted;
        REQUIRE(reparse(printed, reprinted));
        CHECK(reprinted == printed);
    };
    check("import sys\n# c\nm = 1\n", "import sys\n# c\nm = 1");
    check("# h\nimport sys, os\n# c\nm = 1\n", "# h\nimport sys, os\n# c\nm = 1");
    check("from a import b\n# c\nm = 1\n", "from a import b\n# c\nm = 1");
    check("from a import (b,\n    c)\n# c\nm = 1\n", "from a import b, c\n# c\nm = 1");
    check("import sys  # inline\n# c\nm = 1\n", "import sys  # inline\n# c\nm = 1");
    check("import a; import b\n# c\nm = 1\n", "import a\nimport b\n# c\nm = 1");
    check("def f():\n    import a\n    # c\n    return a\n",
          "def f():\n    import a\n    # c\n    return a");
    check("if x: import a  # inline\n# c\nm = 1\n", "if x:\n    import a  # inline\n# c\nm = 1");
    check("if x: y = 2  # inline\n# c\nm = 1\n", "if x:\n    y = 2  # inline\n# c\nm = 1");
    check("if x: import a\n# c\nm = 1\n", "if x:\n    import a\n# c\nm = 1");
}
