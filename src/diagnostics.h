#pragma once

//
// The diagnostics of lython: one record the parser and sema both emit
//
//  * a stable `code` ("E-name-undefined"), the key a consumer (an LSP quickfix, an MCP tool,
//    TIDE) keys its behaviour on
//  * a `severity` (error | warning | info | hint): only an error stops a program, the others
//    are reported. Nothing emits a warning yet, `lython lint` and `lython rvm --strict` decide
//    through `is_blocking` / `has_blocking` what fails
//  * the message of the error, the file it was found in
//  * the `range` of the node it points at: python's four location attributes (lineno,
//    col_offset, end_lineno, end_col_offset), 0 based columns, -1 when the node has none
//  * the related locations that explain it ("first defined here")
//
// The record carries the AST node it points at (`anchor`, not owned): the text printer prints
// the statement it belongs to when the lexer has no source line, and an in process consumer
// (TIDE) can ask for the definition of the name. A `Diagnostic` is only valid while the module
// it came from lives.
//
// `SemanticAnalyser::diagnostics` and `Parser::diagnostics` return the records of a module, the
// text printers (SemaErrorPrinter, ParsingErrorPrinter) print them, `diagnostics_json.h`
// serializes them.
//

#include "ast/nodes.h"
#include "dtypes.h"

namespace lython {

// the AST uses -2 for an unknown location and an empty Optional for an unknown end: a range
// member is -1 when the node has none
constexpr int DIAGNOSTIC_UNKNOWN = -1;

enum class Severity {
    Error,
    Warning,
    Info,
    Hint,
};

// "error" | "warning" | "info" | "hint"
char const* severity_name(Severity severity);

// only an error stops the program (`lython lint`, `lython rvm --strict`): a warning, an info or
// a hint is reported and the exit status stays the one of the errors
bool is_blocking(Severity severity);

// python's four location attributes of a node, -1 (DIAGNOSTIC_UNKNOWN) when it has none
struct DiagnosticRange {
    int lineno         = DIAGNOSTIC_UNKNOWN;
    int col_offset     = DIAGNOSTIC_UNKNOWN;
    int end_lineno     = DIAGNOSTIC_UNKNOWN;
    int end_col_offset = DIAGNOSTIC_UNKNOWN;

    // the range of the node (nullptr: an unknown range)
    static DiagnosticRange of(CommonAttributes const* node);
    // the range of the node of an AST node (its family tells which one carries the attributes)
    static DiagnosticRange of(Node const* node);
    // the range of a token (its line, its byte columns)
    static DiagnosticRange of(int32 lineno, int32 col_offset, int32 end_col_offset);
    // the range of the token a parsing error received: the line it is on, a newline or an end of
    // file token being counted on the line after the statement it ends (one line up), except an
    // end of file that is not at the beginning of its line (see ParsingErrorPrinter::print_tok)
    static DiagnosticRange of_token(int32 lineno,
                                    int32     col_offset,
                                    int32     end_col_offset,
                                    bool      at_end,
                                    bool      is_eof);

    // the attributes of the node of an AST node (nullptr when it is not an expression, a
    // statement or a pattern): the family tells which one carries them
    static CommonAttributes const* attributes(Node const* node);

    bool known() const { return lineno > 0; }
};

// a location that explains the diagnostic ("first defined here")
struct RelatedLocation {
    String          message;
    DiagnosticRange range;
};

struct Diagnostic {
    // the stable code of the problem ("E-name-undefined")
    String   code;
    // error | warning | info | hint
    Severity severity = Severity::Error;
    // the message of the error, as the text printer prints it ("NameError: name 'x' is not
    // defined")
    String message;
    // the file the diagnostic was found in ("<input>" when the source has no name)
    String file;
    // the range of the node it points at
    DiagnosticRange        range;
    // the locations that explain it
    Array<RelatedLocation> related;
    // the AST node it points at (not owned, nullptr when the diagnostic has no node): the text
    // printer prints its statement when the lexer has no source line, an in process consumer
    // (TIDE) asks the definition of the name through it. A record that was remapped (line_file /
    // line below) has none: its node belongs to the snippet it was analysed from, which is gone
    // by the time the record is printed
    Node const* anchor = nullptr;
    // the file and the line the diagnostic is reported at when they are not the ones of its
    // node: a doctest example is analysed as its own snippet, so the node it points at is on the
    // line 1 of that snippet and not on the line of the `>>>` inside the file. Empty file /
    // -1 line: the diagnostic is reported where its node is (the default)
    String line_file;
    int    line = DIAGNOSTIC_UNKNOWN;
    // the text of `line` in `line_file`: the printer prints it as its source line and underlines
    // the range of the diagnostic on it. The columns of the range are the ones of the snippet the
    // node was analysed from: the printer shifts them by the indentation of `line_text` and by
    // the `>>> ` / `... ` prompt of the line, so the `^` lands under the expression of the line
    // of the file. Empty: the printer asks its lexer for the line
    String line_text;
};

// the diagnostics that stop the program (the errors), and how many of them there are
bool        has_blocking(Array<Diagnostic> const& diagnostics);
std::size_t count_blocking(Array<Diagnostic> const& diagnostics);

}  // namespace lython
