#include <catch2/catch_test_macros.hpp>

#include "doctest/extract.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lexer/token.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// the fixtures live in tests/cases/doctest, read like the other case folders
static fs::path case_path(std::string const& name) {
    return fs::path(_SOURCE_DIRECTORY) / "tests" / "cases" / "doctest" / name;
}

// lython::String is a std::basic_string with a custom allocator
static lython::String to_string(std::string const& s) {
    return lython::String(s.begin(), s.end());
}

static lython::String read_case(std::string const& name) {
    std::ifstream in(case_path(name));
    REQUIRE(in.is_open());
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return to_string(s);
}

static lython::Array<lython::DoctestBlock> python_blocks(std::string const& name) {
    return lython::extract_python_doctests(to_string(case_path(name).string()), read_case(name));
}

// the qualname of the first block of a source text, for the cases that do not need a fixture
static lython::String qualname_of(std::string const& text) {
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    REQUIRE(blocks.size() == 1);
    return blocks[0].qualname;
}

// the examples of one qualname, in the order of the file
static std::vector<lython::DoctestExample> examples_of(std::string const& name, std::string const& qualname) {
    std::vector<lython::DoctestExample> out;
    for (auto const& block: python_blocks(name)) {
        if (block.qualname == to_string(qualname)) {
            for (auto const& example: block.examples) {
                out.push_back(example);
            }
        }
    }
    return out;
}

TEST_CASE("doctest_passing_example") {
    auto const ex = examples_of("extract.py", "<module>");
    REQUIRE(ex.size() == 1);
    CHECK(ex[0].source == "1 + 1");
    CHECK(ex[0].want == "2");
    CHECK_FALSE(ex[0].expect_exception);
    CHECK_FALSE(ex[0].directive.ellipsis);
    CHECK_FALSE(ex[0].directive.skip);
}

TEST_CASE("doctest_multiline_example") {
    auto const ex = examples_of("extract.py", "multi");
    REQUIRE(ex.size() == 1);
    // the `...` lines are joined to the `>>>` line, the prompts stripped
    CHECK(ex[0].source == "for i in range(3):\n    print(i)");
    CHECK(ex[0].want == "0\n1\n2");
}

TEST_CASE("doctest_directive_on_continuation") {
    // a `# doctest:` on a `...` line is a directive of the example and is not part of its
    // source (CPython's _find_options scans every source line)
    auto const ex = examples_of("extract.py", "directive_on_continuation");
    REQUIRE(ex.size() == 1);
    CHECK(ex[0].source == "print(1,\n      2)");
    CHECK(ex[0].want == "1 2");
    CHECK(ex[0].directive.ellipsis);
}

TEST_CASE("doctest_annotated_def") {
    // a `def` with an annotated parameter keeps its docstring: the `:` of the annotation is
    // inside brackets, only the `:` at depth 0 ends the header (round-2 bug B)
    CHECK(qualname_of("def f(x: int) -> int:\n    \"\"\"\n    >>> 1\n    1\n    \"\"\"\n") == "f");
    CHECK(qualname_of("class C:\n    def m(self, a: int):\n        \"\"\"\n        >>> 2\n        2\n        \"\"\"\n") == "C.m");
    CHECK(qualname_of("def g(k=lambda v: v):\n    \"\"\"\n    >>> 3\n    3\n    \"\"\"\n") == "g");
}

TEST_CASE("doctest_async_def") {
    // an `async def` is a function: its frame opens at the `async`, not at the end of the
    // keyword (round-2 bug A)
    CHECK(qualname_of("async def am():\n    \"\"\"\n    >>> 1\n    1\n    \"\"\"\n") == "am");
    CHECK(qualname_of("class A:\n    async def m(self):\n        \"\"\"\n        >>> 2\n        2\n        \"\"\"\n") == "A.m");
}

TEST_CASE("doctest_class_method_qualname") {
    // a class with two methods: the qualname of the second one is the class and the method
    // (round-2 bug A: the class frame was dropped by the first method's dedent)
    CHECK(qualname_of("class A:\n    def a(self):\n        return 1\n\n    def b(self):\n        \"\"\"\n        >>> 1\n        1\n        \"\"\"\n")
          == "A.b");
}

TEST_CASE("doctest_spaced_directive") {
    // `#   doctest:   +ELLIPSIS` is a directive (CPython's regex is `#\s*doctest:\s*`)
    auto const blocks = lython::extract_python_doctests(
        to_string("<string>"),
        to_string("def f():\n    \"\"\"\n    >>> print(1)  #   doctest:   +ELLIPSIS\n    1\n    \"\"\"\n"));
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 1);
    CHECK(blocks[0].examples[0].directive.ellipsis);
}

TEST_CASE("doctest_no_examples_no_block") {
    // a docstring without a `>>>` gives no block
    std::string const text =
        "def f():\n"
        "    \"\"\"no example here\"\"\"\n"
        "    return 1\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    CHECK(blocks.empty());
}


TEST_CASE("doctest_blankline") {
    auto const ex = examples_of("extract.py", "commented");
    REQUIRE(ex.size() == 2);
    // the `# doctest: +SKIP` line of the block is not an example and is not part of one either
    CHECK(ex[0].source == "print('x')");
    CHECK(ex[0].want == "x");
    CHECK(ex[1].source == "print()");
    // `<BLANKLINE>` is kept as written: the runner translates it
    CHECK(ex[1].want == "<BLANKLINE>");
    // the block default of the same docstring reaches both examples
    CHECK(ex[0].directive.skip);
    CHECK(ex[1].directive.skip);
}

TEST_CASE("doctest_expected_exception") {
    auto const with_message = examples_of("extract.py", "raises");
    REQUIRE(with_message.size() == 1);
    CHECK(with_message[0].expect_exception);
    CHECK(with_message[0].exception_type == "ValueError");
    CHECK(with_message[0].exception_message == "bad");
    // the indented lines of the traceback are the body, not the exception
    CHECK(with_message[0].want == "  ...\nValueError: bad");

    auto const any_message = examples_of("extract.py", "raises_any_message");
    REQUIRE(any_message.size() == 1);
    CHECK(any_message[0].expect_exception);
    CHECK(any_message[0].exception_type == "ValueError");
    CHECK(any_message[0].exception_message == "");
    CHECK(any_message[0].want == "  ...\nValueError");
}

TEST_CASE("doctest_directives") {
    auto const blocks = python_blocks("directives.py");
    REQUIRE(blocks.size() == 2);

    // one directive on each `>>>` line of the first block
    REQUIRE(blocks[0].examples.size() == 4);
    CHECK(blocks[0].examples[0].directive.ellipsis);
    CHECK_FALSE(blocks[0].examples[0].directive.skip);
    CHECK(blocks[0].examples[1].directive.normalize_whitespace);
    CHECK(blocks[0].examples[2].directive.skip);
    CHECK(blocks[0].examples[3].directive.ignore_exception_detail);
    CHECK(blocks[0].examples[3].expect_exception);

    // a `# doctest: +NAME` on its own line is the default of the whole block
    REQUIRE(blocks[1].module_default.skip);
    REQUIRE(blocks[1].examples.size() == 2);
    CHECK(blocks[1].examples[0].directive.skip);
    CHECK(blocks[1].examples[1].directive.skip);
    CHECK_FALSE(blocks[1].examples[0].directive.ellipsis);
}

TEST_CASE("doctest_directive_merge") {
    lython::DoctestDirective block;
    block.skip = true;
    lython::DoctestDirective example;
    example.ellipsis = true;
    block.merge(example);
    CHECK(block.skip);
    CHECK(block.ellipsis);
}

TEST_CASE("doctest_directive_forms") {
    // the leading `+` is optional, several names are comma separated, an unknown name is
    // ignored and the directive comment is not part of the example's source
    std::string const text =
        "\"\"\"Forms.\n\n"
        ">>> print(1)  # doctest: ELLIPSIS\n"
        "1\n\n"
        ">>> print(2)  # doctest: +ELLIPSIS, +SKIP\n"
        "2\n\n"
        ">>> print(3)  # doctest: +NOSUCHDIRECTIVE\n"
        "3\n"
        "\"\"\"\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 3);
    CHECK(blocks[0].examples[0].directive.ellipsis);
    CHECK(blocks[0].examples[0].source == "print(1)");
    CHECK(blocks[0].examples[1].directive.ellipsis);
    CHECK(blocks[0].examples[1].directive.skip);
    CHECK(blocks[0].examples[1].source == "print(2)");
    CHECK_FALSE(blocks[0].examples[2].directive.ellipsis);
    CHECK_FALSE(blocks[0].examples[2].directive.skip);
    CHECK(blocks[0].examples[2].source == "print(3)");
}

TEST_CASE("doctest_indentation") {
    // a docstring indented by four (a function) and one indented by six (a method, as
    // lib/enum.py's `      >>> Color.RED`) both come out dedented
    auto const function = examples_of("extract.py", "module_function");
    REQUIRE(function.size() == 1);
    CHECK(function[0].source == "1 + 1");
    CHECK(function[0].want == "2");
    // the `>>>` is on file line 16 (extract.py), the block is dedented by its own indentation
    CHECK(function[0].line == 16);
    CHECK(function[0].indent == 4);

    // the method of `lib/enum.py`: its docstring is indented by six and its `>>>` by eight, so
    // the block is dedented by six and the two lines of the example still line up
    auto const method = examples_of("extract.py", "Color.name");
    REQUIRE(method.size() == 1);
    CHECK(method[0].source == "Color.RED");
    CHECK(method[0].want == "<Color.RED: 1>");
    CHECK(method[0].line == 34);
    CHECK(method[0].indent == 10);

    // the same, indented by eight and ten
    auto const nested = examples_of("nested.py", "Color.method");
    REQUIRE(nested.size() == 1);
    CHECK(nested[0].source == "Color.BLUE");
    CHECK(nested[0].want == "<Color.BLUE: 2>");
    CHECK(nested[0].line == 22);
    CHECK(nested[0].indent == 10);

    // the exact shape of lib/enum.py: a module function whose docstring is indented by four and
    // whose `>>>` is indented by six, the output at the same column as the `>>>`
    auto const enum_shape = examples_of("enum_shape.py", "color_name");
    REQUIRE(enum_shape.size() == 1);
    CHECK(enum_shape[0].source == "Color.RED");
    CHECK(enum_shape[0].want == "<Color.RED: 1>");
    CHECK(enum_shape[0].line == 13);
    CHECK(enum_shape[0].indent == 6);
}

TEST_CASE("doctest_line_of_example") {
    // the `line` of an example is the file line of its `>>>`: the fixture has a blank line and
    // a comment before the block, so a wrong offset shows up here
    auto const lines = python_blocks("lines.py");
    REQUIRE(lines.size() == 2);

    // the module docstring: its `>>>` is on line 4
    REQUIRE(lines[0].examples.size() == 1);
    CHECK(lines[0].examples[0].line == 4);

    // `spaced()`: the blank line and the two examples of its docstring
    REQUIRE(lines[1].examples.size() == 2);
    CHECK(lines[1].examples[0].line == 14);
    CHECK(lines[1].examples[1].line == 17);

    // the offset of a block is the line of the first line of its docstring body
    CHECK(lines[1].offset == 12);
}

TEST_CASE("doctest_qualname") {
    auto const blocks = python_blocks("qualname.py");
    REQUIRE(blocks.size() == 3);
    CHECK(blocks[0].qualname == "<module>");
    CHECK(blocks[1].qualname == "Widget");
    CHECK(blocks[2].qualname == "Widget.method");

    CHECK(blocks[0].examples[0].source == "print('module')");
    CHECK(blocks[1].examples[0].source == "print('class')");
    CHECK(blocks[2].examples[0].source == "print('method')");

    // the name of a block nested in an `if` / a `for` is the one of the block that encloses it:
    // the identifier of an `if` / a `for` is not part of a qualname
    CHECK(qualname_of("if True:\n    def f():\n        \"\"\"\n        >>> print('f')\n        f\n        \"\"\"\n")
          == "f");
    CHECK(qualname_of("for item in items:\n    def g():\n        \"\"\"\n        >>> print('g')\n        g\n        \"\"\"\n")
          == "g");
    CHECK(qualname_of("class A:\n    def f(self):\n        \"\"\"\n        >>> print('f')\n        f\n        \"\"\"\n")
          == "A.f");
    CHECK(qualname_of("class A:\n    class B:\n        \"\"\"\n        >>> print('B')\n        B\n        \"\"\"\n")
          == "A.B");
    CHECK(qualname_of("def f():\n    \"\"\"\n    >>> print('f')\n    f\n    \"\"\"\n") == "f");
}

TEST_CASE("doctest_rst_file") {
    auto const blocks = lython::extract_text_doctests(
        to_string(case_path("nested.rst").string()), read_case("nested.rst"),
        lython::DoctestKind::ReStructuredText);
    REQUIRE(blocks.size() == 2);

    // the indented block: two examples, dedented
    REQUIRE(blocks[0].examples.size() == 2);
    CHECK(blocks[0].examples[0].source == "1 + 1");
    CHECK(blocks[0].examples[0].want == "2");
    CHECK(blocks[0].examples[1].source == "for i in range(2):\n    print(i)");
    CHECK(blocks[0].examples[1].want == "0\n1");
    // the offset is the line of the first `>>>`
    CHECK(blocks[0].offset == 6);

    // the block at the top level
    REQUIRE(blocks[1].examples.size() == 1);
    CHECK(blocks[1].examples[0].source == "'a' + 'b'");
    CHECK(blocks[1].examples[0].want == "'ab'");
    CHECK(blocks[1].offset == 18);
}

TEST_CASE("doctest_md_file") {
    auto const blocks = lython::extract_text_doctests(
        to_string(case_path("blocks.md").string()), read_case("blocks.md"),
        lython::DoctestKind::Markdown);
    // the fenced ```lython block, the bare fenced block, the one outside any fence and the
    // fenced one indented by four
    REQUIRE(blocks.size() == 4);
    CHECK(blocks[0].examples[0].source == "1 + 1");
    CHECK(blocks[0].examples[0].want == "2");
    CHECK(blocks[0].offset == 6);
    CHECK(blocks[1].examples[0].source == "2 * 3");
    CHECK(blocks[1].examples[0].want == "6");
    CHECK(blocks[2].examples[0].source == "'a' + 'b'");
    CHECK(blocks[2].examples[0].want == "'ab'");

    // the indented fenced block: dedented by its own indentation, the want keeps the two
    // columns it has beyond the `>>>` (round-3 bug C)
    REQUIRE(blocks[3].examples.size() == 1);
    CHECK(blocks[3].examples[0].source == "print('  x')");
    CHECK(blocks[3].examples[0].want == "  x");
    // the block is dedented by its own indentation, so the example's own indent is 0
    CHECK(blocks[3].examples[0].indent == 0);
}

TEST_CASE("doctest_text_file_has_no_qualname") {
    auto const blocks = lython::extract_text_doctests(
        to_string(case_path("blocks.md").string()), read_case("blocks.md"),
        lython::DoctestKind::Markdown);
    REQUIRE_FALSE(blocks.empty());
    CHECK(blocks[0].qualname == "");
    CHECK(blocks[0].filename == to_string(case_path("blocks.md").string()));
}

TEST_CASE("doctest_indented_output_is_want") {
    // an indented line after a `>>>` is the expected output, not the source (as CPython):
    // `>>> print("  hi")` followed by `  hi` gives source `print("  hi")` and want `  hi`
    std::string const text =
        "\"\"\"Indented output.\n\n"
        ">>> print('  hi')\n"
        "  hi\n"
        "\"\"\"\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 1);
    CHECK(blocks[0].examples[0].source == "print('  hi')");
    CHECK(blocks[0].examples[0].want == "  hi");
}

TEST_CASE("doctest_example_indent") {
    // an example's `indent` is the indentation of its `>>>` in the file, as CPython's doctest,
    // and the want keeps the spaces it has beyond it (values checked against DocTestParser)
    auto const blocks = python_blocks("indent.py");
    REQUIRE(blocks.size() == 5);

    // the module docstring does not open with a newline, so there is no block-level dedent:
    // the example's `indent` is its absolute indentation inside the docstring text (4), and
    // the want line is stripped of that indent, keeping the two columns it has beyond the `>>>`
    REQUIRE(blocks[0].examples.size() == 1);
    CHECK(blocks[0].examples[0].indent == 4);
    CHECK(blocks[0].examples[0].source == "print('  x')");
    CHECK(blocks[0].examples[0].want == "  x");

    // `outer()`: the `>>>` is at the absolute indentation 6 inside the docstring text, and the
    // want line keeps the two columns it has beyond the `>>>`
    REQUIRE(blocks[1].examples.size() == 1);
    CHECK(blocks[1].examples[0].indent == 6);
    CHECK(blocks[1].examples[0].source == "print('  x')");
    CHECK(blocks[1].examples[0].want == "  x");

    // `nested()`: the `>>>` is at the absolute indentation 10 inside the docstring text, and
    // the want line keeps the two columns it has beyond the `>>>`
    REQUIRE(blocks[2].examples.size() == 1);
    CHECK(blocks[2].examples[0].indent == 10);
    CHECK(blocks[2].examples[0].want == "  x");

    // docstrings that open with a newline: no block-level dedent. Counting the block
    // indentation twice, or dedenting by the first line's indentation, strips the want again
    REQUIRE(blocks[3].examples.size() == 2);
    CHECK(blocks[3].examples[0].line == 32);
    CHECK(blocks[3].examples[0].indent == 4);
    CHECK(blocks[3].examples[0].want == "  x");
    CHECK(blocks[3].examples[1].line == 34);
    CHECK(blocks[3].examples[1].indent == 6);
    CHECK(blocks[3].examples[1].want == "  y");
    REQUIRE(blocks[4].examples.size() == 1);
    CHECK(blocks[4].examples[0].line == 43);
    CHECK(blocks[4].examples[0].indent == 4);
    CHECK(blocks[4].examples[0].want == "  x");
}

TEST_CASE("doctest_traceback_after_continuation") {
    // a `...` continuation followed by a Traceback is an expected exception (as CPython):
    // the traceback is detected from the first expected-output line, not from the `>>>` line
    std::string const text =
        "\"\"\"Traceback after a continuation.\n\n"
        ">>> for x in [1]:\n"
        "...     int('bad')\n"
        "Traceback (most recent call last):\n"
        "  ...\n"
        "ValueError: bad\n"
        "\"\"\"\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 1);
    CHECK(blocks[0].examples[0].source == "for x in [1]:\n    int('bad')");
    CHECK(blocks[0].examples[0].expect_exception);
    CHECK(blocks[0].examples[0].exception_type == "ValueError");
    CHECK(blocks[0].examples[0].exception_message == "bad");
}

TEST_CASE("doctest_directive_inside_string") {
    // a `# doctest:` inside a string literal is not a directive (as CPython's
    // _OPTION_DIRECTIVE_RE): the source keeps the whole line and the want is not truncated
    std::string const text =
        "\"\"\"Directive inside a string.\n\n"
        ">>> print('# doctest: x')\n"
        "# doctest: x\n"
        "\"\"\"\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 1);
    CHECK(blocks[0].examples[0].source == "print('# doctest: x')");
    CHECK(blocks[0].examples[0].want == "# doctest: x");
}

TEST_CASE("doctest_prose_traceback_is_not_an_example") {
    // a `Traceback (most recent call last):` line with no `>>>` before it is prose, not the
    // start of an example (as CPython)
    std::string const text =
        "\"\"\"Prose.\n\n"
        "Traceback (most recent call last):\n"
        "  File \"x\", line 1\n"
        "ValueError: bad\n"
        "\"\"\"\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    CHECK(blocks.empty());
}

TEST_CASE("doctest_non_docstring_string_is_not_collected") {
    // a triple-quoted string that is not a docstring (the first statement of a module or of a
    // `def` / `class` body) is not collected (as CPython's DocTestFinder reads `__doc__`)
    std::string const text =
        "def f():\n"
        "    s = \"\"\"\n"
        "    >>> 6\n"
        "    6\n"
        "    \"\"\"\n"
        "    return s\n";
    auto const blocks = lython::extract_python_doctests(to_string("<string>"), to_string(text));
    CHECK(blocks.empty());

    // a string in an `if` body is not a docstring either
    std::string const in_if =
        "if True:\n"
        "    \"\"\"\n"
        "    >>> 6\n"
        "    6\n"
        "    \"\"\"\n";
    CHECK(lython::extract_python_doctests(to_string("<string>"), to_string(in_if)).empty());
}
