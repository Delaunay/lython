#include "diagnostics.h"

namespace lython {

char const* severity_name(Severity severity) {
    switch (severity) {
    case Severity::Error: return "error";
    case Severity::Warning: return "warning";
    case Severity::Info: return "info";
    case Severity::Hint: return "hint";
    }
    return "error";
}

bool is_blocking(Severity severity) { return severity == Severity::Error; }

DiagnosticRange DiagnosticRange::of(CommonAttributes const* node) {
    DiagnosticRange range;
    if (node == nullptr) {
        return range;
    }
    if (node->lineno > 0) {
        range.lineno = node->lineno;
    }
    if (node->col_offset >= 0) {
        range.col_offset = node->col_offset;
    }
    if (node->end_lineno.has_value() && node->end_lineno.value() > 0) {
        range.end_lineno = node->end_lineno.value();
    }
    if (node->end_col_offset.has_value() && node->end_col_offset.value() >= 0) {
        range.end_col_offset = node->end_col_offset.value();
    }
    return range;
}

DiagnosticRange DiagnosticRange::of(Node const* node) {
    return of(attributes(node));
}

CommonAttributes const* DiagnosticRange::attributes(Node const* node) {
    if (node == nullptr) {
        return nullptr;
    }
    switch (node->family()) {
    case NodeFamily::Expression: return (CommonAttributes const*)(ExprNode const*)node;
    case NodeFamily::Statement: return (CommonAttributes const*)(StmtNode const*)node;
    case NodeFamily::Pattern: return (CommonAttributes const*)(Pattern const*)node;
    default: return nullptr;
    }
}

DiagnosticRange DiagnosticRange::of(int32 lineno, int32 col_offset, int32 end_col_offset) {
    DiagnosticRange range;
    if (lineno > 0) {
        range.lineno = lineno;
    }
    if (col_offset >= 0) {
        range.col_offset = col_offset;
    }
    if (end_col_offset > col_offset) {
        range.end_col_offset = end_col_offset;
    }
    return range;
}

DiagnosticRange DiagnosticRange::of_token(int32 lineno,
                                         int32     col_offset,
                                         int32     end_col_offset,
                                         bool      at_end,
                                         bool      is_eof) {
    // a newline or an end of file token is counted on the line after the statement it ends, so
    // the error is on the line of the statement: one line up. An end of file is the exception,
    // it stays on the line it is on unless it is at the beginning of one (print_tok's rule), and
    // a line below 1 stays where it is
    if (at_end && (!is_eof || col_offset == 0) && lineno > 1) {
        lineno -= 1;
    }
    return of(lineno, col_offset, end_col_offset);
}

bool has_blocking(Array<Diagnostic> const& diagnostics) {
    for (Diagnostic const& diagnostic: diagnostics) {
        if (is_blocking(diagnostic.severity)) {
            return true;
        }
    }
    return false;
}

std::size_t count_blocking(Array<Diagnostic> const& diagnostics) {
    std::size_t count = 0;
    for (Diagnostic const& diagnostic: diagnostics) {
        if (is_blocking(diagnostic.severity)) {
            count += 1;
        }
    }
    return count;
}

bool diagnostic_allowed(Diagnostic const& diagnostic, AnalysisOptions const& options) {
    String const& code = diagnostic.code;
    // the codes the command line enabled: reported whatever the mode is
    for (String const& enabled: options.enabled_codes) {
        if (enabled == code) {
            return true;
        }
    }
    return level_allowed(diagnostic_level(code), options.mode);
}

bool diagnostic_shown(Diagnostic const& diagnostic, AnalysisOptions const& options) {
    String const& code = diagnostic.code;
    // the codes the command line dropped (`--disable-code`): a display choice, applied here at the
    // consumer and not by the analyser
    for (String const& disabled: options.disabled_codes) {
        if (disabled == code) {
            return false;
        }
    }
    return diagnostic_allowed(diagnostic, options);
}

namespace {

Array<Diagnostic> keep(Array<Diagnostic> diagnostics, AnalysisOptions const& options,
                       bool (*shown)(Diagnostic const&, AnalysisOptions const&)) {
    Array<Diagnostic> kept;
    kept.reserve(diagnostics.size());
    for (Diagnostic const& diagnostic: diagnostics) {
        if (shown(diagnostic, options)) {
            kept.push_back(diagnostic);
        }
    }
    return kept;
}

}  // namespace

Array<Diagnostic> filter_diagnostics(Array<Diagnostic> diagnostics, AnalysisOptions const& options) {
    return keep(diagnostics, options, &diagnostic_shown);
}

Array<Diagnostic> filter_for_mode(Array<Diagnostic> diagnostics, AnalysisOptions const& options) {
    return keep(diagnostics, options, &diagnostic_allowed);
}

}  // namespace lython
