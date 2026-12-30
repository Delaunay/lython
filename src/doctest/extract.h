#pragma once

//
// The doctests of a source: text in, records out
//
// `extract_python_doctests` walks the tokens of a python (or lython) source and collects the
// `>>>` examples of every docstring, `extract_text_doctests` collects the `>>>` blocks of a
// .rst / .md file. Nothing runs the examples and nothing parses them: this is the collection
// step of `lython doc` / `lython tests`, a library any host can call.
//
// The records follow python's doctest (doctest.py is the reference): the `>>>` / `...` /
// expected output state machine, `<BLANKLINE>`, the `Traceback (most recent call last):` form
// of an expected exception, the `# doctest: +DIRECTIVE` comments and the block defaults.
//
// A `DoctestBlock` is one docstring (or one region of a text file): its examples share a
// `qualname` ("<module>", "mod.Class.method") that names the example in a test id. Each example
// is dedented by its own `>>>` indentation (python's doctest uses each example's own
// indentation, not the one of the block).
//

#include "dtypes.h"

namespace lython {

// where the text comes from
enum class DoctestKind {
    PyFile,
    ReStructuredText,
    Markdown,
};

// `# doctest: +ELLIPSIS, +SKIP`
struct DoctestDirective {
    bool ellipsis                = false;
    bool normalize_whitespace    = false;
    bool skip                    = false;
    bool ignore_exception_detail = false;
    bool report_unified_diffs    = false;

    // the directives of `other` are added to these ones (a block default, then the example's)
    void merge(DoctestDirective const& other) {
        ellipsis                = ellipsis || other.ellipsis;
        normalize_whitespace    = normalize_whitespace || other.normalize_whitespace;
        skip                    = skip || other.skip;
        ignore_exception_detail = ignore_exception_detail || other.ignore_exception_detail;
        report_unified_diffs    = report_unified_diffs || other.report_unified_diffs;
    }
};

struct DoctestExample {
    // the lines of the example, the `>>> ` / `... ` prompts stripped, joined with '\n'
    String source;
    // the expected output, without its last newline
    String want;
    // the expected output is a `Traceback (most recent call last):` block
    bool   expect_exception = false;
    // the exception of the traceback: "" is any exception, the message is "" when any message
    // is accepted (`ValueError` alone)
    String exception_type;
    String exception_message;
    // the directives of the example (`# doctest: +SKIP` on its `>>>` line)
    DoctestDirective directive;
    // 1 based line of the `>>>` inside the file it was read from
    int line = 0;
    // the common indentation of the block, stripped from every line
    int indent = 0;
};

struct DoctestBlock {
    // the file the block was read from
    String filename;
    // 1 based line of the first text line of the block inside that file
    int  offset = 0;
    // "<module>", "mod.Class.method"
    String qualname;
    Array<DoctestExample> examples;
    // the directives of a `# doctest: +NAME` on its own line at the top of the block
    DoctestDirective module_default;
};

// The `>>>` examples of the docstrings of a python source text: a triple-quoted string that
// starts a block (a module, a function, a class), as python's doctest collects them
Array<DoctestBlock> extract_python_doctests(String const& filename, String const& text);

// The `>>>` blocks of a .rst / .md file: a `>>>` starts a block, a line at column 0 that is
// neither a `>>>`, a `...` nor a blank line ends it (python's doctest.testfile)
Array<DoctestBlock> extract_text_doctests(String const& filename, String const& text,
                                          DoctestKind kind);

}  // namespace lython