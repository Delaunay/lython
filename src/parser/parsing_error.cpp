#include "parsing_error.h"

#include "ast/ops.h"
#include "lexer/lexer.h"
#include "lexer/unlex.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

namespace lython {

ParsingError::ParsingError(Array<int> expected, Token token, Node* obj, CodeLocation loc):
    ParsingError(expected, token, loc) {
    switch (obj->family()) {
    case NodeFamily::Expression: expr = (ExprNode*)obj; break;
    case NodeFamily::Pattern: pat = (Pattern*)obj; break;
    case NodeFamily::Statement: stmt = (StmtNode*)obj; break;
    default: break;
    }
}

void add_wip_expr(ParsingError& err, StmtNode* stmt) { err.stmt = stmt; }

void add_wip_expr(ParsingError& err, ExprNode* expr) { err.expr = expr; }

void add_wip_expr(ParsingError& err, Node* expr) {
    switch (expr->family()) {
    case NodeFamily::Expression: err.expr = (ExprNode*)expr; break;
    case NodeFamily::Pattern: err.pat = (Pattern*)expr; break;
    case NodeFamily::Statement: err.stmt = (StmtNode*)expr; break;
    default: break;
    }
}

Node* get_expr(ParsingError const& error) {
    if (error.stmt) {
        return error.stmt;
    } else if (error.expr) {
        return error.expr;
    } else if (error.pat) {
        return error.pat;
    }
    return nullptr;
}

CommonAttributes* get_code_loc(ParsingError const& error) {
    if (error.stmt) {
        return error.stmt;
    } else if (error.expr) {
        return error.expr;
    } else if (error.pat) {
        return error.pat;
    }
    return nullptr;
}

String get_parent(ParsingError const& error) {
    if (error.stmt) {
        return shortprint(get_parent(error.stmt));
    } else if (error.expr) {
        return shortprint(get_parent(error.expr));
    } else if (error.pat) {
        return shortprint(get_parent(error.pat));
    }

    return "<module>";
}

String get_filename(ParsingErrorPrinter* printer) {
    if (printer->lexer) {
        return printer->lexer->file_name();
    }
    return "<input>";
}

void ParsingErrorPrinter::print_ast(ParsingError const& error,
                                    Node*               node,
                                    CommonAttributes*   srcloc) {
    // Print what we were able to parse
    {
        bool written = false;

        if (node) {
            auto         noline_buf = NoNewLine(out);
            std::ostream noline(&noline_buf);
            codeline();
            noline << str(node);
            noline.flush();
            written = true;
        }

        // Print the tokens that we were not able to parse
        if (error.remaining.size() > 0) {
            Unlex unlex;
            unlex.format(out, error.remaining);
            written = true;
        }

        if (written) {
            // Underline error if possible
            if (srcloc) {
                underline(*srcloc);
            } else {
                underline(error.received_token);
            }
        }
    }
}

// the line the printer prints a parsing error on: the line of the token that was received, a
// newline or an end of file token being counted on the line after the statement it ends
int printed_line(ParsingError const& error) {
    Token const& tok = error.received_token;
    bool         at_end = tok.type() == tok_newline || tok.type() == tok_eof || tok.type() == tok_desindent;
    return at_end && (tok.type() != tok_eof || tok.col() != 0) ? tok.line() - 1 : tok.line();
}

// the node an error points at (its own range, not the one of the token that was received): the
// annotation scope errors (the value of a type alias, the bound of a type parameter, the
// annotations of a generic) carry the offending expression, the caret is under it whatever line
// it is on. The other errors of the parser keep the caret of the token that was received: their
// node is only the one they were parsing (a lexer error, an unexpected token), and their caret
// is only moved onto it when it is on another line than the one the parser stopped on
CommonAttributes const* pointed_node(ParsingError const& error) {
    // the attributes of the expression the error points at: an expression that spans several
    // lines has no single caret, the error is reported where the parser stopped
    CommonAttributes const* attr = error.offender != nullptr ? (CommonAttributes const*)error.offender
                                                             : (error.stmt != nullptr
                                                                    ? (CommonAttributes const*)error.stmt
                                                                    : (error.expr != nullptr
                                                                           ? (CommonAttributes const*)error.expr
                                                                           : (error.pat != nullptr
                                                                                      ? (CommonAttributes const*)error.pat
                                                                                      : nullptr)));
    if (attr == nullptr || attr->lineno <= 0) {
        return nullptr;
    }
    if (attr->end_lineno.has_value() && attr->end_lineno.value() != attr->lineno) {
        return nullptr;
    }
    // the errors of the annotation scope point at the expression that holds the forbidden one:
    // the caret is under it even when it is on the line the parser stopped on (`type X = await
    // y`: the `await` expression is on that line). The other errors keep the caret of the token
    // that was received unless their node is on another line
    if (error.offender != nullptr) {
        return attr;
    }
    // the errors of the parser itself (an unexpected token, a lexer error) carry the node they
    // were parsing: only the ones that point at a node of their own are about that node
    if (error.expected_tokens.size() > 0 || !error.message.empty() ||
        (error.stmt == nullptr && error.expr == nullptr && error.pat == nullptr)) {
        return nullptr;
    }
    Token const& tok = error.received_token;
    return (attr->lineno != tok.line() && attr->lineno != printed_line(error)) ? attr : nullptr;
}

void ParsingErrorPrinter::print_tok(ParsingError const& error, CommonAttributes* srcloc) {
    Unlex unlex;

    // the source line when the lexer kept it, the columns of the tokens refer to it;
    // a newline or eof token is on the next line, the tokens of the statement are printed
    String source;
    bool   complete = false;
    Token const& tok = error.received_token;
    bool   at_end   = tok.type() == tok_newline || tok.type() == tok_eof || tok.type() == tok_desindent;
    // an error that points at a node of its own (the annotation scope errors): the caret is under
    // that node, the source line of the node it is on
    int    line     = tok.line();
    CommonAttributes const* pointed = lexer != nullptr ? pointed_node(error) : nullptr;

    if (pointed != nullptr) {
        line = pointed->lineno;
    }

    // an error that points at a node of its own (the annotation scope errors) is printed on the
    // line of that node: the source line of it, not the one of the token that was received. The
    // other errors keep the printing they had: the line of the token that was received, and its
    // source line only when the statement did not end too early
    if ((error.offender != nullptr || !at_end) && lexer != nullptr &&
        lexer->source_line(line, source, complete) && complete) {
        current_line = source;
    } else if (at_end && lexer != nullptr) {
        // the statement ended too early: the line it ends on, `^` after its last character
        // (a newline token is counted on the next line)
        if (tok.type() != tok_eof || tok.col() == 0) {
            line -= 1;
        }
        if (line >= 1 && lexer->source_line(line, source, complete)) {
            current_line = source;
            codeline() << current_line;
            underline(Token(tok_eof, line, int32(source.size())));
            return;
        }
        StringStream text;
        unlex.format(text, error.line);
        current_line = text.str();
    } else {
        StringStream line;
        unlex.format(line, error.line);
        current_line = line.str();
    }

    codeline() << current_line;

    // the indentation errors are about the line, python's `^`:
    //  - none for an unexpected indent and a TabError
    //  - after the line for an unindent that does not match an outer block
    //  - under the first character of the statement otherwise (expected an indented block)
    if (error.error_kind == "IndentationError" || error.error_kind == "TabError") {
        String const& message = error.message;
        if (error.error_kind == "TabError" || message.rfind("unexpected indent", 0) == 0) {
            return;
        }
        if (message.rfind("unindent does not match", 0) == 0) {
            underline(Token(tok_eof, tok.line(), int32(current_line.size())));
            return;
        }
        underline(Token(int8('^'), line, tok.begin_col() + 1));
        return;
    }

    // Underline error if possible
    if (pointed != nullptr) {
        underline(*pointed);
        return;
    }

    underline(error.received_token);
}

Diagnostic ParsingErrorPrinter::diagnostic_of(ParsingError const& error, String const& file) {
    Diagnostic diag;
    diag.code     = code(error);
    diag.severity = Severity::Error;
    diag.message  = error.error_kind + ": " + message(error);
    diag.file     = file;

    // the node the parser was working on: an in process consumer finds its scope in it (the
    // printer has the tokens of the line, it prints them)
    Node* anchor = error.stmt;
    if (anchor == nullptr) {
        anchor = error.expr;
    }
    if (anchor == nullptr) {
        anchor = error.pat;
    }
    diag.anchor = anchor;

    // the line of the printer: the one of the token that was received (a newline or an end of
    // file token is on the line after the statement it ends)
    Token const& tok = error.received_token;
    bool         at_end = tok.type() == tok_newline || tok.type() == tok_eof || tok.type() == tok_desindent;
    diag.range = DiagnosticRange::of_token(tok.line(), tok.begin_col(), tok.end_col(), at_end, tok.type() == tok_eof);
    if (diag.range.lineno <= 0) {
        diag.range = DiagnosticRange::of(anchor);
    }
    // the record and the caret of the printer are on the same line: an error that points at a
    // node of its own (the annotation scope errors) is reported under that node, not under the
    // token that was received
    CommonAttributes const* pointed = pointed_node(error);
    if (pointed != nullptr) {
        DiagnosticRange range = DiagnosticRange::of(pointed);
        if (range.known()) {
            diag.range = range;
        }
    }
    return diag;
}

String ParsingErrorPrinter::code(ParsingError const& error) {
    String const& kind = error.error_kind;
    if (kind == "IndentationError") {
        return "E-indentation";
    }
    if (kind == "TabError") {
        return "E-tab";
    }
    if (kind == "RecursionError") {
        return "E-recursion";
    }
    return "E-syntax";
}

void ParsingErrorPrinter::print(ParsingError const& error) {
    String            filename = get_filename();
    Node*             node     = get_expr(error);
    CommonAttributes* srcloc   = get_code_loc(error);
    String            parent   = get_parent(error);

    int line = error.received_token.line();

    firstline() << "File \"" << filename << "\", line " << line << ", in " << parent;

// Lython own code loc
#if WITH_LOG
    if (with_compiler_code_loc) {
        newline() << error.loc.repr();
    }
#endif

    // Error message
    if (false) {
        print_ast(error, node, srcloc);
    } else {
        print_tok(error, srcloc);
    }

    errorline() << error.error_kind << ": " << message(error);
    end();
}

String ParsingErrorPrinter::message(ParsingError const& error) {
    if (error.expected_tokens.size() > 0 && error.received_token.type() == tok_incorrect &&
        !error.received_token.identifier().empty()) {
        // the lexer explains what is wrong (invalid character, unterminated string)
        return error.received_token.identifier();
    }
    if (error.expected_tokens.size() > 0) {
        Array<String> toks;
        std::transform(std::begin(error.expected_tokens),
                       std::end(error.expected_tokens),
                       std::back_inserter(toks),
                       [](int tok) -> String { return to_human_name(tok); });

        String expected = join("|", toks);
        return String("Expected: ") + expected + " token but got " + to_human_name(error.received_token.type());
    }
    return error.message;
}

String shortprint(Node const* node) {
    if (node->kind == NodeKind::FunctionDef) {
        FunctionDef const* fun = static_cast<FunctionDef const*>(node);
        return str(fun->name);
    }
    if (node->kind == NodeKind::ClassDef) {
        ClassDef const* def = static_cast<ClassDef const*>(node);
        return str(def->name);
    }
    if (node->kind == NodeKind::Module) {
        return "<module>";
    }
    return str(node);
}

Node const* get_parent(Node const* parent) {
    Node const* n = parent->get_parent();
    Node const* p = parent;

    while (n != nullptr) {

        if (n->kind == NodeKind::Module) {
            return n;
        }

        if (n->kind == NodeKind::FunctionDef) {
            return n;
        }
        p = n;
        n = n->get_parent();
    }

    return p;
}

}  // namespace lython
