// #include "cases.h"
#include "cases_sample.h"

#include <catch2/catch_all.hpp>
#include <sstream>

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
    REQUIRE(out.find("|  ^\n") != String::npos);

    // the block keeps going after the unexpected indent: one error, `return` is in the function
    out = diagnostics("def f():\n    x = 1\n            y = 2\n    return 1\nz = 1 +\n");
    INFO(out);
    REQUIRE(out.find("Parsing error messages (2)") != String::npos);
    REQUIRE(out.find("|            ^\n") != String::npos);
    REQUIRE(out.find("|z = 1 +\n") != String::npos);

    // a dedent must go back to the column of an outer block
    out = diagnostics("if x:\n    a = 1\n  b = 2\nc = 1 +\n");
    INFO(out);
    REQUIRE(out.find("IndentationError: unindent does not match any outer indentation level") !=
            String::npos);
    REQUIRE(out.find("|  b = 2\n") != String::npos);
    REQUIRE(out.find("|  ^\n") != String::npos);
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
    }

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
    // TODO: check the end_col_offset of the expressions ending the line (see TODO)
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
    at(value(stmt("x = not a", 4)), 8, -1);
    at(value(stmt("x = lambda: a", 4)), 8, -1);
    at(value(stmt("x = yield a", 4)), 8, -1);
    at(value(stmt("x = (None, False)", 4)), 8, -1);
    at(cast<TupleExpr>(value(stmt("x = (None, False)", 4)))->elts[1], 15, 20);
    stmt("None", 4);
    stmt("a", 4);
    stmt("yield a", 4);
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

// Comments inside brackets are allowed (python), they are not kept
TEST_CASE("Parser_Comment_In_Brackets") {
    auto check = [](String const& code, String const& expected) {
        INFO(code);
        REQUIRE(strip(parse_it(code)) == expected);
    };
    check("print(1 # c\n)", "print(1)");
    check("[1, # a\n 2]", "[1, 2]");
    check("x = {  # a\n    # b\n    1: 2,  # c\n    3: 4,\n}", "x = {1: 2, 3: 4}");
    check("x = {1,  # a\n     2}", "x = {1, 2}");
    check("x = (  # a\n    1,\n)", "x = 1,");
    check("f(a,  # a\n  b=1,  # b\n  *c,  # c\n  **d)", "f(a, *c, b=1, **d)");
    check("x[  # a\n    1:  # b\n    2]", "x[1:2]");
    check("from m import (  # a\n    b,  # b\n    # c\n    d,\n)", "from m import b, d");
    check("[i  # a\n for i in y  # b\n if i]", "[i for i in y if i]");
    check("def f(a,  # a\n      b=2,  # b\n      ):  # c\n    pass",
          "def f(a, b=2):  # c\n    pass");
    check("class C(  # a\n    B,\n):\n    pass", "class C(B):\n    pass");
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
         "    x = (yield) if a else b\n    x = lambda : (yield)\n    x = {(yield): (yield)}\n"
         "    x = (yield),\n    x = f\"{(yield)}\"\n    for x in (yield):\n        pass\n");

    // await takes a primary
    same("async def h():\n    x = await (a + b)\n    x = await (lambda : 1)\n"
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
    same("x = [y for y in z if (w := y)]\nx = lambda : (y := 1)\nx = (y := 1), 2\nx = (y := (1, 2))\n");
    same("x = f\"{(y := 3)} {(lambda : 1)}\"\n");

    // the operand of a star is an `|` expression
    check("f(*a or b)\n", "f(*(a or b))\n");
    check("f(*a if b else c)\n", "f(*(a if b else c))\n");
    same("x = [*a, *(b or c), *await d]\nx = {**(a or b), **c}\nf(**a or b)\n");

    // lambda and conditional expressions
    same("f(lambda : 1)\nf((lambda : 1)())\nx = (lambda : 1) if a else b\nx = a if b else (lambda : 1)\n");
    same("x = (a if b else c) if d else e\nx = a if (b if c else d) else e\nf(a if b else c)\n");
    same("f((x for x in y))\nf((x for x in y), 1)\n");

    // an attribute of an int literal: `5.real` lexes as the float `5.` followed by a name
    same("x = (5).real\nx = (1_000).imag\nx = (5).to_bytes(2, 'big')\n");
    check("x = 5 .real\n", "x = (5).real\n");
    same("x = 5.0.real\nx = 1e5.real\nx = 0x10.real\nx = 5j.imag\nx = True.real\nx = 'a'.upper()\n");
    same("x = (-5).real\n");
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

    // the tuple spans its elements (python: col_offset 2, end_col_offset 4)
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
    same("type X = lambda : 1\n");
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
