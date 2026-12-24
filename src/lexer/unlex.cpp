#include "lexer/unlex.h"
#include "lexer/literals.h"

namespace lython {

std::ostream& Unlex::format(std::ostream& out, Array<Token> const& tokens) {
    for (auto& tok: tokens) {
        format(out, tok);

        if (should_stop) {
            should_stop = false;
            break;
        }
    }
    return out;
}

static bool is_operator_token(Token const& token) {
    switch (token.type()) {
    case tok_operator:
    case tok_in:
    case tok_assign:
    case tok_augassign:
    case tok_walrus:
    case tok_arrow: return true;
    default: return false;
    }
}

// operators that are unary when they do not follow an operand
static bool can_be_unary(String const& name) {
    return name == "+" || name == "-" || name == "~" || name == "*" || name == "**" || name == "!";
}

// Text of a string literal, the token holds the decoded value
static String string_literal(Token const& token, bool raw, bool fstring) {
    String const& value = token.identifier();

    if (token.type() == tok_docstring) {
        if (raw) {
            return "\"\"\"" + value + "\"\"\"";
        }
        // real newlines are fine inside triple quotes
        String body;
        for (char c: value) {
            if (c == '\\' || c == '"') {
                body.push_back('\\');
            }
            body.push_back(c);
        }
        return "\"\"\"" + body + "\"\"\"";
    }

    if (raw) {
        char quote = value.find('"') != String::npos ? '\'' : '"';
        return String(1, quote) + value + String(1, quote);
    }

    if (fstring) {
        // braces are kept as written, the f-string body is not interpreted here
        return "\"" + escape_string(value, '"', false) + "\"";
    }
    return quote_string(value);
}

std::ostream& Unlex::format(std::ostream& out, Token const& token, int indent) {
    if (indent > 0)
        indent_level = indent;

    // because indent_level is static we need a token to reset the value
    if (token.type() == tok_eof) {
        reset();
        return out;
    }

    // Invisible Token
    if (token.type() == tok_indent) {
        indent_level += 1;
        return out;
    }

    if (token.type() == tok_desindent) {
        indent_level -= 1;
        return out;
    }

    if (token.type() == tok_newline) {
        emptyline = true;
        prev_atom = false;
        prev_glue = false;

        if (stop_on_newline) {
            should_stop = stop_on_newline;
            return out;
        }

        out << std::endl;
        return out;
    }

    int8 type = token.type();

    // What we are about to print
    // --------------------------
    String text;
    bool   atom    = false;  // this token ends an operand
    bool   glue    = false;  // no space after this token
    bool   nospace = false;  // no space before this token
    bool   raw     = false;
    bool   fstring = false;

    if (type == tok_comment) {
        // a comment on its own line is printed at its column: the lexer emits the comments
        // before the indentation tokens, a comment closing a block is not part of it
        if (emptyline) {
            int32 column = token.col() - int32(token.identifier().size()) - 1;
            if (token.col() < 0 || column < 0) {
                column = indent_level * LYTHON_INDENT;
            }
            out << String(std::size_t(column), ' ');
        }
        out << (emptyline ? "" : "  ") << "#" << token.identifier();
        emptyline = false;
        prev_atom = false;
        prev_glue = false;
        return out;
    }

    if (is_operator_token(token)) {
        String const& name = token.operator_name();
        text               = name.empty() ? keyword_as_string()[type] : name;

        if (type == tok_operator && can_be_unary(name) && !prev_atom) {
            // unary: -a, *args, **kwargs
            glue = true;
        }
        // a decorator at the start of a line: @deco
        if (name == "@" && emptyline) {
            glue = true;
        }
    } else if (type == tok_dot) {
        text    = ".";
        glue    = true;
        nospace = !prev_int;
    } else if (type == tok_ellipsis) {
        text = "...";
        atom = true;
    } else if (type == tok_formatstr) {
        text = token.identifier();
        glue = true;
        for (char c: text) {
            raw     = raw || c == 'r' || c == 'R';
            fstring = fstring || c == 'f' || c == 'F';
        }
    } else if (type == tok_string || type == tok_docstring) {
        // the literal as written when the lexer kept it
        text = token.source().empty() ? string_literal(token, prev_raw, prev_fstring) : token.source();
        atom = true;
    } else if (type == tok_incorrect && !token.source().empty()) {
        // invalid literal, the identifier holds the error message
        text = token.source();
        atom = true;
    } else if (type == tok_identifier || type == tok_int || type == tok_float ||
               type == tok_imaginary || type == tok_incorrect) {
        text = token.identifier();
        atom = true;
    } else if (keyword_as_string()[type].size() > 0) {
        text = keyword_as_string()[type];
        // None, True, False
        atom = type == tok_none || type == tok_true || type == tok_false;
    } else if (type > 0) {
        char c = char(type);
        text   = String(1, c);

        switch (c) {
        case '(':
        case '[':
        case '{':
            glue    = true;
            // call / subscript: f(x), a[i]
            nospace = prev_atom;
            break;
        case ')':
        case ']':
        case '}':
            atom    = true;
            nospace = true;
            break;
        case ',':
        case ':':
        case ';': nospace = true; break;
        case '@':
            // decorator
            glue = emptyline;
            break;
        default: break;
        }
    } else {
        text = token.identifier();
    }

    // Print
    // -----
    if (emptyline) {
        if (indent_level > 0) {
            out << String(std::size_t(indent_level * LYTHON_INDENT), ' ');
        }
    } else if (!prev_glue && !nospace) {
        out << ' ';
    }

    out << text;

    prev_int = type == tok_int && !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
                   return std::isdigit((unsigned char)c) || c == '_';
               });
    emptyline    = false;
    prev_atom    = atom;
    prev_glue    = glue;
    prev_raw     = raw;
    prev_fstring = fstring;
    return out;
}

void Unlex::reset() {
    indent_level = 0;
    emptyline    = true;
    prev_atom    = false;
    prev_glue    = false;
    prev_int     = false;
    prev_raw     = false;
    prev_fstring = false;
}
}  // namespace lython
