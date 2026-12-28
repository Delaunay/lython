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

    // the expression the error is about, the statement that holds it
    Node* anchor = expr;
    if (anchor == nullptr) {
        anchor = stmt;
    }
    diag.anchor = anchor;
    diag.range  = DiagnosticRange::of(anchor);

    // the line of the printer: the line of the expression, the one of its statement otherwise
    // (an expression statement has no line of its own)
    if (this->expr != nullptr && this->expr->lineno > 0) {
        diag.range.lineno = this->expr->lineno;
    } else if (stmt != nullptr) {
        diag.range.lineno = stmt->lineno;
    }
    return diag;
}

// the text printer of a diagnostic: the source line the lexer kept (its columns refer to it),
// the text of the node it points at otherwise, the `^` under its range
void SemaErrorPrinter::print(Diagnostic const& diag) {
    String parent;
    if (diag.anchor != nullptr) {
        parent = shortprint(get_parent(diag.anchor));
    } else {
        parent = "<module>";
    }

    int line = diag.range.lineno;

    firstline() << "File \"" << diag.file << "\", line " << line << ", in " << parent;

    {
        auto         noline_buf = NoNewLine(out);
        std::ostream noline(&noline_buf);
        codeline();

        // the source line when the lexer kept it, the text of the statement the node belongs to
        // otherwise (an expression statement has no line of its own)
        String source;
        bool   complete = false;
        bool   written  = false;

        if (line > 0 && lexer != nullptr && lexer->source_line(line, source, complete) &&
            complete) {
            current_line = source;
            written      = true;
        } else if (diag.anchor != nullptr) {
            StmtNode* stmt = diag.anchor->family() == NodeFamily::Statement
                               ? (StmtNode*)diag.anchor
                               : get_parent_stmt((Node*)diag.anchor);
            current_line   = stmt != nullptr ? str(stmt) : str(diag.anchor);
            written        = true;
        }
        noline << current_line;
        noline.flush();

        if (written && diag.anchor != nullptr) {
            underline(diag.range);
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
