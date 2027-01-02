#include "sema/errors.h"
#include "ast/ops.h"
#include "lexer/lexer.h"
#include "parser/parsing_error.h"
#include "utilities/names.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {

std::string TypeError::message(String const& lhs_v,
                               String const& lhs_t,
                               String const& rhs_v,
                               String const& rhs_t) {
    Array<String> msg = {"TypeError: "};
    if (!lhs_v.empty()) {
        msg.push_back("expression `");
        msg.push_back((lhs_v));
        msg.push_back("` ");
    }
    if (!lhs_v.empty() && !lhs_t.empty()) {
        msg.push_back("of ");
    }
    if (!lhs_t.empty()) {
        msg.push_back("type `");
        msg.push_back((lhs_t));
        msg.push_back("` ");
    }

    msg.push_back("is not compatible with ");
    if (!rhs_v.empty()) {
        msg.push_back("expression `");
        msg.push_back((rhs_v));
        msg.push_back("` ");
    }
    if (!rhs_v.empty() && !rhs_t.empty()) {
        msg.push_back("of ");
    }
    if (!rhs_t.empty()) {
        msg.push_back("type `");
        msg.push_back((rhs_t));
        msg.push_back("`");
    }
    return std::string(join("", msg));
}
std::string TypeError::message() const {
    auto _str = [](ExprNode* _expr) {
        if (_expr == nullptr)
            return String();
        return str(_expr);
    };
    return message(_str(lhs_v), _str(lhs_t), _str(rhs_v), _str(rhs_t));
}

std::string RedeclaredName::message() const {
    int lineno = -1;
    if (first != nullptr) {
        if (CommonAttributes const* attrs = DiagnosticRange::attributes(first)) {
            lineno = attrs->lineno;
        }
    }
    return message(str(name), str(old_t), str(new_t), lineno, annotated);
}

std::string RedeclaredName::message(String const& name,
                                    String const& old_t,
                                    String const& new_t,
                                    int           lineno,
                                    bool          annotated) {
    String where;
    if (lineno > 0) {
        where = fmt::format(" at line {}", lineno);
    }
    if (annotated) {
        return fmt::format("TypeError: '{}' redeclared as {}, was {}{}", name, new_t, old_t, where);
    }
    return fmt::format("TypeError: '{}' is {}, it cannot be a {}; annotate it Any to allow both",
                       name,
                       old_t,
                       new_t);
}

std::string NameError::message() const {
    return fmt::format("NameError: name '{}' is not defined", str(name));
}

std::string AttributeError::message() const { return message(str(obj->name), str(attr)); }

std::string AttributeError::message(String const& name, String const& attr) {
    return fmt::format("AttributeError: '{}' has no attribute '{}'", name, attr);
}

std::string UnsupportedOperand::message() const { return message(operand, str(lhs_t), str(rhs_t)); }

std::string
UnsupportedOperand::message(String const& operand, String const& lhs_t, String const& rhs_t) {
    return fmt::format(
        "TypeError: unsupported operand type(s) for {}: '{}' and '{}'", operand, lhs_t, rhs_t);
}

std::string ModuleNotFoundError::message() const { return message(str(module)); }

std::string ModuleNotFoundError::message(String const& module) {
    return fmt::format("ModuleNotFoundError: No module named '{}'", module);
}

std::string ImportError::message() const { return message(str(module), str(name)); }

std::string ImportError::message(String const& module, String const& name) {
    return fmt::format("ImportError: cannot import name {} from '{}'", name, module);
}

std::string RecursiveDefinition::message() const { return message(fun, cls); }

std::string RecursiveDefinition::message(ExprNode const* fun, ClassDef const* cls) {
    return "RecursiveDefinition: ";
}

String get_parent(SemaException const& error) {
    if (error.stmt != nullptr) {
        return shortprint(get_parent(error.stmt));
    }
    return "<module>";
}

Diagnostic SemaException::diagnostic(String const& file) const {
    Diagnostic diag;
    diag.code     = code;
    diag.severity = Severity::Error;
    diag.message  = what();
    diag.file     = file;

    // the node the error is about: the expression it points at, the statement otherwise
    Node const* anchor = expr;
    if (anchor == nullptr) {
        anchor = stmt;
    }
    diag.anchor  = anchor;
    diag.range   = DiagnosticRange::of(anchor);
    diag.related = related;

    // the line of the printer: the line of the expression, the one of its statement otherwise
    // (an expression statement has no line of its own)
    if (expr != nullptr && expr->lineno > 0) {
        diag.range.lineno = expr->lineno;
    } else if (stmt != nullptr) {
        diag.range.lineno = stmt->lineno;
    }
    return diag;
}

// the indentation of a line: the number of spaces it starts with (a tab counts as one)
int indent_of(String const& line) {
    int n = 0;
    for (char c: line) {
        if (c != ' ') {
            break;
        }
        n += 1;
    }
    return n;
}

// the length of the prompt of the line a diagnostic was remapped to: `>>> ` or `... ` (the
// example was read with its prompts stripped, so its columns start where the prompt ends), or 0
// for any other line
int prompt_of(String const& line) {
    std::size_t k = 0;
    while (k < line.size() && line[k] == ' ') {
        k += 1;
    }
    // `>>>` and `...`: the prompt is the three characters and the spaces after them
    if (k + 3 > line.size() || line[k + 0] != line[k + 1] || line[k + 1] != line[k + 2]) {
        return 0;
    }
    if ((line[k] != '>' && line[k] != '.') || k + 3 < line.size()) {
        return 0;
    }
    std::size_t end = k + 3;
    while (end < line.size() && line[end] == ' ') {
        end += 1;
    }
    return int(end - k);
}

// the text printer of a diagnostic: the source line the lexer kept (its columns refer to it),
// the text of the statement the error points at otherwise, the `^` under the range of the
// expression the error points at (an error about a statement alone has no `^`)
void SemaErrorPrinter::print(Diagnostic const& diag) {
    String parent = "<module>";
    // a diagnostic that was remapped to a line of another file (a doctest example): its node is
    // the one of the snippet it was analysed from, a printer that reads it would print a tree
    // that is not the one of the file the record names
    bool remapped = !diag.line_file.empty() || diag.line > DIAGNOSTIC_UNKNOWN;
    if (diag.anchor != nullptr && !remapped) {
        parent = shortprint(get_parent(diag.anchor));
    }

    // the file and the line the diagnostic is reported at: its own when it has none (the range
    // of its node), the ones it was remapped to otherwise (a doctest example: the line of the
    // `>>>` inside the file, not the line of the snippet the node comes from)
    int  line     = diag.line > 0 ? diag.line : diag.range.lineno;
    String where  = diag.line_file.empty() ? diag.file : diag.line_file;

    firstline() << "File \"" << where << "\", line " << line << ", in " << parent;

    {
        auto         noline_buf = NoNewLine(out);
        std::ostream noline(&noline_buf);
        codeline();

        // the source line of the expression the error points at (its columns refer to it), the
        // text of the statement it belongs to otherwise
        String source;
        bool   complete = false;
        bool   written  = false;
        int    shift    = 0;

        if (remapped) {
            // the text of the line the diagnostic is reported at (the runner gives it: the
            // example was compiled as a snippet of its own). The columns of the record are the
            // ones of that snippet: they are shifted by the indentation of the line and by the
            // `>>> ` / `... ` prompt of the example, so the `^` lands under the expression of the
            // line of the file and not under its prompt
            current_line = diag.line_text;
            written      = true;
            shift        = indent_of(diag.line_text) + prompt_of(diag.line_text);
        } else {
            // the line of the expression, the one of its statement otherwise (an expression
            // statement has no line of its own)
            int lineno = diag.anchor != nullptr && diag.anchor->family() == NodeFamily::Expression
                             ? diag.range.lineno
                             : -1;

            if (lineno > 0 && lexer != nullptr && lexer->source_line(lineno, source, complete) &&
                complete) {
                current_line = source;
                written      = true;
            } else if (diag.anchor != nullptr) {
                StmtNode const* stmt = diag.anchor->family() == NodeFamily::Statement
                                         ? (StmtNode const*)diag.anchor
                                         : get_parent_stmt(const_cast<Node*>(diag.anchor));
                current_line         = stmt != nullptr ? str(stmt) : str(diag.anchor);
                written              = true;
            }
        }
        noline << current_line;
        noline.flush();

        // the `^` under the expression the error is about: an error that points at a statement
        // alone (`import nope`) has none. A record that was remapped has no anchor (its node is
        // gone with the snippet it was analysed from): the line it is printed on is the one of
        // the example, so the range of the record is underlined on it
        if (written && (remapped || (diag.anchor != nullptr &&
                                     diag.anchor->family() == NodeFamily::Expression))) {
            DiagnosticRange range = diag.range;
            if (remapped) {
                // the columns of the record are the ones of the snippet the node was analysed
                // from: the `^` lands at the same place inside `line_text` as it would land
                // inside the source line of the file
                range.col_offset     = std::max(0, shift + range.col_offset);
                range.end_col_offset = range.end_col_offset >= 0
                                           ? range.end_col_offset + shift
                                           : -1;
                // the record names the file it was remapped to: the printer prints its own
                // line, not the one of the snippet the node comes from
                current_line = diag.line_text;
            }
            underline(range);
        }
    }

    errorline() << diag.message;
    end();
}

String SemaErrorPrinter::filename(AbstractLexer* lexer) {
    if (lexer != nullptr) {
        return lexer->file_name();
    }
    return "<input>";
}

// the printer of the errors of the analyser: the record of the error, the file of the lexer
void SemaErrorPrinter::print(SemaException const& err) { print(err.diagnostic(filename(lexer))); }

}  // namespace lython
