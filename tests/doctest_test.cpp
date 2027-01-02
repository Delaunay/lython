#include <catch2/catch_test_macros.hpp>

#include "doctest/extract.h"
#include "doctest/runner.h"
#include "diagnostics.h"
#include "diagnostics_json.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "lexer/token.h"
#include "logging/logging.h"
#include "parser/parser.h"
#include "rvm/compiler.h"
#include "rvm/library.h"
#include "rvm/vm.h"
#include "sema/importlib.h"
#include "sema/sema.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace lython;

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

// ---------------------------------------------------------------------------
// the runner: the examples of tests/cases/doctest/run.py, run by a real VM
// ---------------------------------------------------------------------------

namespace {

using rvm::VM;

// the blocks of tests/cases/doctest/run.py
lython::DoctestList<lython::DoctestBlock> run_blocks() {
    return lython::doctests_in_file(case_path("run.py").string());
}

// the block of one qualname of tests/cases/doctest/run.py
lython::DoctestBlock run_block(std::string const& qualname) {
    for (lython::DoctestBlock const& block: run_blocks()) {
        if (std::string(block.qualname.data(), block.qualname.size()) == qualname) {
            return block;
        }
    }
    throw std::runtime_error("no doctest block for " + qualname);
}

// the globals of the module under test: the examples see them, they never write into them
rvm::Module* test_module(rvm::VM& vm) {
    rvm::Module* module = vm.new_module("run");
    // the module is a GC object the host holds: it is pinned like the repl does
    vm.pins.push_back(rvm::TValue::object(module));
    return module;
}

// a VM that writes nowhere: the output of the examples is compared, not printed
struct QuietVM {
    rvm::VM vm;
    QuietVM(): vm() {
        outlog().disable_all();
        vm.out = &err;
        vm.err = &err;
    }
    ~QuietVM() { vm.shutdown(); }
    std::stringstream err;
};

// runs `code` as the module `module` and returns its globals: how a module under test gets the
// names its examples use
rvm::Dict* run_module(rvm::VM& vm, rvm::Module* module, std::string const& code) {
    std::string error;
    rvm::Proto* proto = rvm::compile_source(vm, code, "<test>", error);
    REQUIRE(proto != nullptr);
    REQUIRE(vm.run_module(proto, module).ok);
    return module->globals;
}

// the failures of a result, one per line, for the INFO of a failing check
std::string describe(lython::DoctestResult const& result) {
    std::string out;
    for (lython::DoctestFailure const& failure: result.failures) {
        out += failure.id + ": " + failure.exception + "\n";
    }
    return out;
}

// the lines of `text`, without its trailing newline
std::vector<std::string> lines_of(std::string const& text) {
    std::vector<std::string> out;
    std::string              current;
    for (char c: text) {
        if (c == '\n') {
            out.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    out.push_back(current);
    return out;
}

// the text of the blocks of `paths`, in the order they are collected
std::string block_ids(lython::DoctestList<lython::DoctestBlock> const& blocks) {
    std::string out;
    for (lython::DoctestBlock const& block: blocks) {
        out += std::string(block.filename.data(), block.filename.size()) + "::" +
               std::string(block.qualname.data(), block.qualname.size()) + "\n";
    }
    return out;
}

}  // namespace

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

// ---------------------------------------------------------------------------
// running the examples
// ---------------------------------------------------------------------------

TEST_CASE("doctest_run_passing_example") {
    // `>>> add(2, 3)` / `5`: the example runs in the namespace copied from the module, the value
    // of the expression statement is shown by sys.displayhook (compile mode 'single')
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    rvm::Module* module = test_module(vm);
    run_module(vm, module, "def add(a, b):\n    return a + b\n");

    lython::DoctestResult result = lython::run_doctest_block(vm, run_block("add"), module->globals);
    INFO(describe(result));
    CHECK(result.attempted == 1);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_wrong_output") {
    // the failure carries the example, the expected output, the actual one and a diff of the two
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    auto const blocks = lython::doctests_in_text("<wrong>", "\"\"\"Wrong.\n\n"
                                                 ">>> 2 + 3\n"
                                                 "6\n"
                                                 "\"\"\"\n");
    REQUIRE(blocks.size() == 1);
    lython::DoctestResult result = lython::run_doctest_block(vm, blocks[0], nullptr);
    REQUIRE(result.failed() == 1);

    lython::DoctestFailure const& failure = result.failures[0];
    CHECK(failure.kind == lython::DoctestFailure::Kind::Output);
    CHECK(failure.id == "<wrong>[doctest]");
    CHECK(failure.example_line == 3);
    CHECK(failure.source == "2 + 3");
    CHECK(failure.want == "6");
    CHECK(failure.got == "5\n");
    // the diff shows the expected line removed and the actual one added
    std::vector<std::string> const diff = lines_of(failure.diff);
    bool                       minus = false;
    bool                       plus = false;
    for (std::string const& line: diff) {
        minus = minus || line == "-6";
        plus = plus || line == "+5";
    }
    INFO(failure.diff);
    CHECK(minus);
    CHECK(plus);
}

TEST_CASE("doctest_run_multiline_example") {
    // `>>> for i in range(3):` and its `...     print(i)` continuation: the example is one
    // compound statement, its three lines of output are compared together
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    lython::DoctestBlock block = run_block("loop");
    REQUIRE(block.examples.size() == 1);
    CHECK(block.examples[0].source == "for i in range(3):\n    print(i)");

    lython::DoctestResult result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.attempted == 1);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_expected_exception") {
    // the traceback of the example matches the one it expects
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    lython::DoctestResult const result =
        lython::run_doctest_block(vm, run_block("raises"), nullptr);
    INFO(describe(result));
    CHECK(result.attempted == 1);
    CHECK(result.failed() == 0);

    // a ZeroDivisionError where a ValueError was expected does not match: the failure names the
    // exception that was raised. The message is the one the example expects, so only the type
    // differs and the type check is what makes it fail
    QuietVM      wrong;
    rvm::VM&     wvm = wrong.vm;
    lython::DoctestResult const other =
        lython::run_doctest_block(wvm, run_block("wrong_exception"), nullptr);
    REQUIRE(other.failed() == 1);
    CHECK(other.failures[0].kind == lython::DoctestFailure::Kind::Exception);
    CHECK(other.failures[0].exception == "ZeroDivisionError: division by zero");
}

TEST_CASE("doctest_run_unexpected_exception") {
    // an example that raises and expects nothing is a failure of its own, even when it wrote the
    // output it expects before raising: the exception, not the output, is what happened
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestResult const bare =
        lython::run_doctest_block(vm, run_block("unexpected_exception"), nullptr);
    INFO(describe(bare));
    REQUIRE(bare.failed() == 1);
    CHECK(bare.failures[0].kind == lython::DoctestFailure::Kind::Exception);
    CHECK(bare.failures[0].exception == "ZeroDivisionError: division by zero");

    QuietVM      second;
    rvm::VM&     sv = second.vm;
    rvm::Module* module = test_module(sv);
    run_module(sv, module, "def before():\n    print('before')\n    raise ValueError('boom')\n");

    lython::DoctestResult const after =
        lython::run_doctest_block(sv, run_block("raises_after_output"), module->globals);
    INFO(describe(after));
    REQUIRE(after.failed() == 1);
    CHECK(after.failures[0].kind == lython::DoctestFailure::Kind::Exception);
    CHECK(after.failures[0].exception == "ValueError: boom");
    // the output it wrote before raising is kept in the failure
    CHECK(after.failures[0].got == "before\n");
}

TEST_CASE("doctest_run_skip_is_not_attempted") {
    // `# doctest: +SKIP`: the example is counted as skipped, it is not compiled and not run (its
    // source calls a name that does not exist)
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    lython::DoctestResult const result =
        lython::run_doctest_block(vm, run_block("skipped"), nullptr);
    CHECK(result.attempted == 0);
    CHECK(result.skipped == 1);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_ellipsis") {
    // `+ELLIPSIS`: `a...` matches the ten `a` the example prints
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    lython::DoctestBlock block = run_block("ellipsis");
    REQUIRE(block.examples.size() == 1);
    CHECK(block.examples[0].directive.ellipsis);

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.failed() == 0);

    // without the directive the same example fails
    lython::DoctestExample plain = block.examples[0];
    plain.directive.ellipsis = false;
    lython::DoctestBlock   unrelaxed;
    unrelaxed = block;
    unrelaxed.examples.clear();
    unrelaxed.examples.push_back(plain);
    lython::DoctestResult const strict = lython::run_doctest_block(vm, unrelaxed, nullptr);
    CHECK(strict.failed() == 1);
}

TEST_CASE("doctest_run_ellipsis_pieces") {
    // `...` between two pieces of the expected output: the first piece is a prefix, the last a
    // suffix and the ones between are found left to right (python's _ellipsis_match)
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestBlock block = run_block("ellipsis_middle");
    REQUIRE(block.examples.size() == 3);
    CHECK(block.examples[0].want == "[1, ..., 4]");
    CHECK(block.examples[1].want == "a...b...c");
    CHECK(block.examples[2].want == "a...b");

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.attempted == 3);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_ellipsis_rejected") {
    // the wildcards match only what the prefix and the suffix leave between them, and a want
    // without a wildcard must be equal to the actual output (python's _ellipsis_match)
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestBlock block = run_block("ellipsis_rejected");
    REQUIRE(block.examples.size() == 6);
    for (lython::DoctestExample const& example: block.examples) {
        CHECK(example.directive.ellipsis);
    }
    CHECK(block.examples[0].want == "aa...aa");
    CHECK(block.examples[1].want == "ab");
    CHECK(block.examples[2].want == "a");
    CHECK(block.examples[3].want == "a...xy...y");
    CHECK(block.examples[4].want == "a...d");
    CHECK(block.examples[5].want == "a...q...c");

    // every one of them fails: the prefix and the suffix may not overlap each other (aa...aa vs
    // aaa), a want with no wildcard is compared as it is (ab vs abab, a vs aba), a middle piece
    // may not run into the suffix (a...xy...y vs axy), the pieces must be there (a...d vs abc) and
    // they are found left to right, so a piece that is not there fails (a...q...c vs axxbyyc)
    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.attempted == 6);
    CHECK(result.failed() == 6);
    for (lython::DoctestFailure const& failure: result.failures) {
        CHECK(failure.kind == lython::DoctestFailure::Kind::Output);
    }
}

TEST_CASE("doctest_run_ellipsis_four_dots") {
    // `a....b`: python splits the expected output on `...` (str.split), so the pieces are `a` and
    // `.b` and the example must write `a`, anything, then `.b`
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestBlock block = run_block("ellipsis_four_dots");
    REQUIRE(block.examples.size() == 1);
    CHECK(block.examples[0].want == "a....b");

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.attempted == 1);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_ellipsis_and_whitespace") {
    // +ELLIPSIS together with +NORMALIZE_WHITESPACE: the two texts are normalised first and the
    // wildcards are matched after (python's doctest does the same)
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestBlock block = run_block("ellipsis_and_spacing");
    REQUIRE(block.examples.size() == 1);
    CHECK(block.examples[0].directive.ellipsis);
    CHECK(block.examples[0].directive.normalize_whitespace);

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.failed() == 0);

    // the wildcard is what makes it pass: the same two texts without `...` do not match
    lython::DoctestExample plain = block.examples[0];
    plain.want                  = to_string("a b");
    lython::DoctestBlock   tight;
    tight                      = block;
    tight.examples.clear();
    tight.examples.push_back(plain);
    CHECK(lython::run_doctest_block(vm, tight, nullptr).failed() == 1);
}

TEST_CASE("doctest_run_normalize_whitespace") {
    // `+NORMALIZE_WHITESPACE`: `a b` matches the `a  b` the example prints
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    lython::DoctestBlock block = run_block("spaced");
    REQUIRE(block.examples.size() == 1);
    CHECK(block.examples[0].directive.normalize_whitespace);

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, nullptr);
    INFO(describe(result));
    CHECK(result.failed() == 0);

    lython::DoctestExample plain = block.examples[0];
    plain.directive.normalize_whitespace = false;
    lython::DoctestBlock   unrelaxed = block;
    unrelaxed.examples.clear();
    unrelaxed.examples.push_back(plain);
    CHECK(lython::run_doctest_block(vm, unrelaxed, nullptr).failed() == 1);
}

TEST_CASE("doctest_run_blankline") {
    // `<BLANKLINE>` is an empty line: `>>> print()` writes one
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    rvm::Module* module = test_module(vm);
    run_module(vm, module, "def add(a, b):\n    return a + b\n");

    lython::DoctestBlock block = run_block("<module>");
    lython::DoctestResult const result = lython::run_doctest_block(vm, block, module->globals);
    INFO(describe(result));
    // the four examples of the module docstring, the last one is the `<BLANKLINE>` one
    CHECK(result.attempted == 4);
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_examples_share_the_namespace") {
    // the examples of one docstring are one session: the second sees the assignment of the first
    QuietVM      module_vm;
    rvm::VM&     vm = module_vm.vm;
    rvm::Module* module = test_module(vm);
    run_module(vm, module, "def add(a, b):\n    return a + b\n");

    lython::DoctestBlock block = run_block("<module>");
    REQUIRE(block.examples.size() == 4);
    CHECK(block.examples[1].source == "total = add(20, 22)");
    CHECK(block.examples[2].source == "total");

    lython::DoctestResult const result = lython::run_doctest_block(vm, block, module->globals);
    INFO(describe(result));
    CHECK(result.failed() == 0);
}

TEST_CASE("doctest_run_globals_are_copied") {
    // the globals of the module are visible to the examples and are not modified by them: the
    // namespace they run in is a copy (python's doctest copies the globals of the module)
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    rvm::Module* module = test_module(vm);
    run_module(vm, module, "def add(a, b):\n    return a + b\n");
    rvm::Dict* globals = module->globals;

    lython::DoctestResult const result =
        lython::run_doctest_block(vm, run_block("<module>"), globals);
    INFO(describe(result));
    CHECK(result.failed() == 0);

    // the assignment of the second example (`total = add(20, 22)`) went into the copy
    CHECK(globals->table.find(vm.str("total")) == nullptr);
    // and the function the examples called is still the one of the module
    CHECK(globals->table.find(vm.str("add")) != nullptr);
}

TEST_CASE("doctest_run_syntax_error") {
    // an example that does not compile is a failure of its own, the message of the compiler is
    // kept (nothing ran)
    QuietVM quiet;
    rvm::VM& vm = quiet.vm;

    lython::DoctestResult const result =
        lython::run_doctest_block(vm, run_block("broken"), nullptr);
    REQUIRE(result.failed() == 1);
    CHECK(result.failures[0].kind == lython::DoctestFailure::Kind::SyntaxError);
    CHECK(result.failures[0].source == "1 +");
    INFO(result.failures[0].exception);
    CHECK(result.failures[0].exception.find("SyntaxError") != std::string::npos);
}

TEST_CASE("doctest_run_file") {
    // run_doctest_file collects the blocks of a file and runs them all: the fixture is written
    // to pass, except the two examples that are meant to fail
    QuietVM      quiet;
    rvm::VM&     vm = quiet.vm;
    rvm::Module* module = test_module(vm);
    run_module(vm, module, "def add(a, b):\n    return a + b\n");

    lython::DoctestResult const result =
        lython::run_doctest_file(vm, module->globals, case_path("run.py").string());
    std::string failed = describe(result);
    for (lython::DoctestFailure const& failure: result.failures) {
        failed += "want [" + failure.want + "] got [" + failure.got + "] diff [" +
                  failure.diff + "]\n";
    }
    INFO(failed);
    // the module docstring (4), add (1), loop (1), ellipsis (1), ellipsis_middle (3),
    // ellipsis_rejected (6), ellipsis_four_dots (1), ellipsis_and_spacing (1), spaced (1),
    // raises (1), wrong_exception (1), unexpected_exception (1), raises_after_output (1),
    // broken (1) and skipped (1, not attempted)
    CHECK(result.attempted == 24);
    // the `+SKIP` one is not attempted
    CHECK(result.skipped == 1);
    // wrong_exception (the ZeroDivisionError), unexpected_exception, raises_after_output,
    // broken (the syntax error) and the six examples of ellipsis_rejected
    CHECK(result.failed() == 10);
}

TEST_CASE("doctest_collect_a_directory") {
    // collect_doctests walks a directory recursively: every fixture of tests/cases/doctest is
    // read, and the module name of a block is the one of its file
    lython::DoctestList<lython::DoctestBlock> const blocks =
        lython::collect_doctests({case_path("").string()});
    std::string const ids = block_ids(blocks);
    INFO(ids);
    CHECK(ids.find("run.py::<module>") != std::string::npos);
    CHECK(ids.find("run.py::add") != std::string::npos);
    // the other fixtures of the folder, so the walk went past run.py
    CHECK(ids.find("extract.py::<module>") != std::string::npos);
    CHECK(ids.find("qualname.py::Widget.method") != std::string::npos);
    // the documents are collected too
    CHECK(ids.find("nested.rst::") != std::string::npos);
    CHECK(ids.find("blocks.md::") != std::string::npos);

    // a module of the standard library: its examples are CPython's, they are not collected
    fs::path const enum_py = fs::path(rvm::default_library_dir()) / "enum.py";
    if (fs::exists(enum_py)) {
        CHECK(lython::doctests_in_file(enum_py.string()).empty());
    }
}

// ---------------------------------------------------------------------------
// the examples of a module are checked by sema (check_doctest_block): a diagnostic is at the
// file of the module and at the line of the `>>>` of its example
// ---------------------------------------------------------------------------

namespace {

// the module `text` analysed by sema: what check_doctest_block checks the examples of a block
// against (its bindings) and what the records it makes name (its source)
struct AnalysedModule {
    std::unique_ptr<Module> tree;
    Lexer                   lex;
    std::unique_ptr<Bindings> bindings;
};

// the source of the fixture, as a lython::String (the lexer reads it)
static lython::String case_text(std::string const& name) {
    std::ifstream in(case_path(name));
    REQUIRE(in.is_open());
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return to_string(s);
}

// the module `code` (at `path`) analysed by sema: its bindings, what check_doctest_block checks
// the examples of its blocks against. The
// source is held by the analyser (`own`), like in `lython tests` (analyse_file): the types sema
// makes from it belong to the module, and the bindings the analyser keeps are the ones of it
AnalysedModule analyse(std::string const& path, lython::String const& code) {
    ImportLib* lib = ImportLib::instance();
    lib->runtime_module = [](String const& name) {
        return rvm::provides_module(std::string(name.c_str()));
    };

    // the source of the analysis and the source the printer reads: two buffers of the same text
    StringBuffer parsed(code, to_string(path));
    Lexer        lex(parsed);
    Parser       parser(lex);
    std::unique_ptr<Module> tree(parser.parse_module());
    REQUIRE_FALSE(parser.has_errors());
    REQUIRE(tree != nullptr);

    GCObject* previous_owner = GCObject::shared_owner();
    GCObject::shared_owner() = tree.get();
    StringBuffer printing(code, to_string(path));
    AnalysedModule module{std::move(tree), Lexer(printing)};
    // the bindings of the module live as long as the module: the records of its examples are
    // made against them (check_doctest_block), and the analyser is gone when they are printed
    std::unique_ptr<Bindings> bindings = std::make_unique<Bindings>();
    module.tree->source = code;
    {
        SemanticAnalyser sema(lib);
        sema.own = module.tree.get();
        module.tree->bindings = bindings.get();
        sema.exec(module.tree.get(), 0);
        // the bindings the analyser made as it walked the module are the ones the examples are
        // checked against: the analyser is gone when they are printed, its bindings are not
        *bindings = sema.bindings;
    }
    module.bindings = std::move(bindings);
    GCObject::shared_owner() = previous_owner;
    return module;
}

std::string printed(Diagnostic const& diagnostic, AbstractLexer* lexer) {
    std::stringstream out;
    SemaErrorPrinter(out, lexer).print(diagnostic);
    return out.str();
}

}  // namespace

TEST_CASE("doctest_checked_example") {
    // tests/cases/doctest/checked.py: every example the sema of the module rejects is reported at
    // the file of the module and at the line of the node of the example that made it, not at the
    // line of the snippet it was analysed from (line 1 of it). The printed text is pinned here,
    // caret included: the `^` is under the expression of the line of the file, past the `>>> ` /
    // `... ` prompt of the example, and an error on a `...` line is reported on that line
    std::string const path = case_path("checked.py").string();
    lython::String const code = case_text("checked.py");
    // every block is checked against the bindings the module has before any example ran: the
    // bindings an example makes are added to them, and they are the ones the next block is
    // checked against, so each block is checked on its own here
    auto const blocks = lython::doctests_in_file(path);
    AnalysedModule module = analyse(path, code);
    // the blocks of the fixture, in the order of the file: the module docstring is a comment here,
    // so the first block is the one of `add`
    std::vector<std::string> names;
    for (lython::DoctestBlock const& block: blocks) {
        names.push_back(std::string(block.qualname.data(), block.qualname.size()));
    }
    INFO(block_ids(blocks));
    CHECK(names == std::vector<std::string>{"add",
                                            "greet",
                                            "total",
                                            "Point",
                                            "area",
                                            "show"});
    REQUIRE(blocks.size() == 6);

    // `add`: the second example calls the module function with the wrong types
    lython::Array<Diagnostic> add;
    INFO("checking add");
    add = lython::check_doctest_block(blocks[0], *module.tree, &module.lex);
    REQUIRE(add.size() == 1);
    CHECK(add[0].line == 14);
    CHECK(std::string(add[0].line_file.data(), add[0].line_file.size()) == path);
    CHECK(std::string(add[0].message.data(), add[0].message.size()) ==
          "TypeError: expression `add(\"a\", \"b\")` of type `(str, str) -> int` is not "
          "compatible with expression `add` of type `(int, int) -> int`");
    // the whole printed record, caret included: the `^` is under `add("a", "b")`, past the
    // `>>> ` of the line of the file
    std::string const text = printed(add[0], &module.lex);
    INFO(text);
    CHECK(text == "File \"" + path + "\", line 14, in <module>\n"
                      "    |    >>> add(\"a\", \"b\")\n"
                      "    |    ^^^^^^^^^^^^^\n"
                      "TypeError: expression `add(\"a\", \"b\")` of type `(str, str) -> int` is "
                      "not compatible with expression `add` of type `(int, int) -> int`\n");

    // `greet`: the name the module does not bind
    lython::Array<Diagnostic> const greet =
        lython::check_doctest_block(blocks[1], *module.tree, &module.lex);
    REQUIRE(greet.size() == 1);
    CHECK(greet[0].line == 25);
    CHECK(std::string(greet[0].message.data(), greet[0].message.size()) ==
          "NameError: name 'unknown_name' is not defined");
    std::string const greet_text = printed(greet[0], &module.lex);
    INFO(greet_text);
    CHECK(greet_text == "File \"" + path + "\", line 25, in <module>\n"
                          "    |    >>> greet(unknown_name)\n"
                          "    |          ^^^^^^^^^^^^\n"
                          "NameError: name 'unknown_name' is not defined\n");

    // `total`: the example is over two lines, the error is on the `...` line: the record is
    // reported at the line of that line of the file (33 + 1), with its text and the `^` under
    // the call, past the `...     ` prompt
    lython::Array<Diagnostic> const total =
        lython::check_doctest_block(blocks[2], *module.tree, &module.lex);
    REQUIRE(total.size() == 1);
    CHECK(total[0].line == 34);
    std::string const total_text = printed(total[0], &module.lex);
    INFO(total_text);
    CHECK(total_text == "File \"" + path + "\", line 34, in <module>\n"
                          "    |    ...     total(i, \"z\")\n"
                          "    |        ^^^^^^^^^^^^^\n"
                          "TypeError: expression `total(i, \"z\")` of type `(int, str) -> int` is "
                          "not compatible with expression `total` of type `(int, int) -> int`\n");

    // `Point`: the docstring of the class is indented, its `>>>` by eight: the `^` is past the
    // indentation and the prompt of the line of the file
    lython::Array<Diagnostic> const point =
        lython::check_doctest_block(blocks[3], *module.tree, &module.lex);
    REQUIRE(point.size() == 1);
    std::string const point_text = printed(point[0], &module.lex);
    INFO(point_text);
    CHECK(point_text.find("File \"" + path + "\", line 42, in <module>") != std::string::npos);
    CHECK(point_text.find(">>> Point(1, 2) > Point(0, 0)") != std::string::npos);
    // the caret is on the line after the source line, under the expression of the example
    std::vector<std::string> const point_lines = lines_of(point_text);
    INFO("point lines: " + std::to_string(point_lines.size()));
    for (std::string const& l: point_lines) {
        INFO(l);
    }
    REQUIRE(point_lines.size() >= 3);
    CHECK(point_lines[2].find("    |") == 0);
    CHECK(point_lines[2].find('^') != std::string::npos);

    // `show`: the examples of one docstring are one session -- the name the first one binds is
    // the one the next two read, and the type of the parameter of the module is the one every
    // example is checked against. The block is checked on its own here (a fresh module): the
    // bindings the blocks checked before it made are the ones it is seeded from otherwise
    AnalysedModule fresh = analyse(path, code);
    lython::Array<Diagnostic> const show =
        lython::check_doctest_block(blocks[5], *fresh.tree, &fresh.lex);
    REQUIRE(show.size() == 2);
    for (Diagnostic const& d: show) {
        INFO(std::string(d.message.data(), d.message.size()) + " @line " + std::to_string(d.line));
        // the two `show(name)` of the examples after the first one: the `name` they read is the
        // one the first example bound, and the type it gave it is not the `str` of the parameter
        CHECK(std::string(d.message.data(), d.message.size()) ==
              "TypeError: expression `show(name)` of type `(name) -> None` is not compatible with "
              "expression `show` of type `(str) -> None`");
    }
}

TEST_CASE("doctest_checked_example_json") {
    // `--json` carries the remapped line: the record of the example holds the file and the line
    // of its `>>>` (line_file / line), the ones of the module do not change
    std::string const path = case_path("checked.py").string();
    AnalysedModule module = analyse(path, case_text("checked.py"));

    auto const blocks = lython::doctests_in_file(path);
    lython::Array<Diagnostic> const records =
        lython::check_doctest_block(blocks[0], *module.tree, &module.lex);
    REQUIRE(records.size() == 1);

    json::Value const record = diagnostic_json(records[0]);
    std::string const text = json::dump(record);
    INFO(text);
    CHECK(text.find("\"line_file\": \"" + path + "\"") != std::string::npos);
    CHECK(text.find("\"line\": 14") != std::string::npos);
    // the range of the record is the one of the snippet the example was analysed from: the
    // printer shifts its columns by the indentation of the line of the file (line 11 of it)
    CHECK(text.find("\"lineno\": 1") != std::string::npos);

    // a record that was not remapped keeps the document it had before: no line_file, no line
    Diagnostic     plain;
    plain.code     = to_string("E-test");
    plain.message  = to_string("m");
    plain.file     = to_string("a.py");
    plain.range    = DiagnosticRange::of(1, 0, 3);
    json::Value const value = diagnostic_json(plain);
    std::string const plain_text = json::dump(value);
    INFO(plain_text);
    CHECK(plain_text.find("line_file") == std::string::npos);
    CHECK(plain_text.find("\"line\"") == std::string::npos);
}

TEST_CASE("doctest_checked_example_is_not_poisoned") {
    // one name, one type across the examples of one docstring: the examples of a block are one
    // session, so the names an example binds reach the next one, but a name the module binds
    // keeps the type the module gave it -- an example that rebinds it with another type does not
    // poison the next one. `x` is a name of the module (`x: int`) and `show` takes a `str`: the
    // second example rebinds `x` with an `int`, and the third one is checked against the `x: int`
    // of the module, like the first one
    std::string const path = "<poisoned>";
    lython::String const code = to_string("x: int = 1\n"
                                          "\n"
                                          "def show(s: str) -> None:\n"
                                          "    '''\n"
                                          "    >>> show(x)\n"
                                          "    >>> x = 2\n"
                                          "    >>> show(x)\n"
                                          "    '''\n"
                                          "    print(s)\n");
    AnalysedModule module = analyse(path, code);

    auto const blocks = lython::extract_python_doctests(to_string(path), code);
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks[0].examples.size() == 3);
    lython::Array<Diagnostic> const records =
        lython::check_doctest_block(blocks[0], *module.tree, &module.lex);
    // two records, both of them the same one: `show` takes the `str` the module gave `x`, and the
    // rebinding of the second example did not change it
    REQUIRE(records.size() == 2);
    for (Diagnostic const& diagnostic: records) {
        INFO(std::string(diagnostic.message.data(), diagnostic.message.size()));
        CHECK(std::string(diagnostic.message.data(), diagnostic.message.size()) ==
              "TypeError: expression `show(x)` of type `(int) -> None` is not compatible with "
              "expression `show` of type `(str) -> None`");
    }
}
