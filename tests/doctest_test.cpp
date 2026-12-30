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

    // the method of `lib/enum.py`: its docstring is indented by six and its `>>>` by eight, so
    // the block is dedented by six and the two lines of the example still line up
    auto const method = examples_of("extract.py", "Color.name");
    REQUIRE(method.size() == 1);
    CHECK(method[0].source == "Color.RED");
    CHECK(method[0].want == "<Color.RED: 1>");

    // the same, indented by eight and ten
    auto const nested = examples_of("nested.py", "Color.method");
    REQUIRE(nested.size() == 1);
    CHECK(nested[0].source == "Color.BLUE");
    CHECK(nested[0].want == "<Color.BLUE: 2>");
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

    // the name of a nested block is the one of the block that encloses it, `if` included
    CHECK(qualname_of("if True:\n    \"\"\"\n    >>> print('nested')\n    nested\n    \"\"\"\n")
          == "<module>");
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
    // the fenced ```lython block, the bare fenced block and the one outside any fence
    REQUIRE(blocks.size() == 3);
    CHECK(blocks[0].examples[0].source == "1 + 1");
    CHECK(blocks[0].examples[0].want == "2");
    CHECK(blocks[0].offset == 6);
    CHECK(blocks[1].examples[0].source == "2 * 3");
    CHECK(blocks[1].examples[0].want == "6");
    CHECK(blocks[2].examples[0].source == "'a' + 'b'");
    CHECK(blocks[2].examples[0].want == "'ab'");
}

TEST_CASE("doctest_text_file_has_no_qualname") {
    auto const blocks = lython::extract_text_doctests(
        to_string(case_path("blocks.md").string()), read_case("blocks.md"),
        lython::DoctestKind::Markdown);
    REQUIRE_FALSE(blocks.empty());
    CHECK(blocks[0].qualname == "");
    CHECK(blocks[0].filename == to_string(case_path("blocks.md").string()));
}