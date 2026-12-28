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
    if (node == nullptr) {
        return DiagnosticRange();
    }
    if (node->family() == NodeFamily::Expression) {
        return of((CommonAttributes const*)(ExprNode const*)node);
    }
    if (node->family() == NodeFamily::Statement) {
        return of((CommonAttributes const*)(StmtNode const*)node);
    }
    if (node->family() == NodeFamily::Pattern) {
        return of((CommonAttributes const*)(Pattern const*)node);
    }
    return DiagnosticRange();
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

}  // namespace lython