
// extension to python AST
#include "parser/parser.h"
#include "lexer/unlex.h"

#include <sstream>

#define TRACE_START2(tok)                        \
    kwtrace_start((this->parsinglog),            \
                  depth,                         \
                  "{}: {} - `{}`",               \
                  to_string(tok.type()).c_str(), \
                  tok.type(),                    \
                  tok.identifier())

#define TRACE_START() TRACE_START2(token())

#define PARSER_THROW(T, err) throw T(err.message)

namespace lython {

// Primary expression
//
//  https://facebook.github.io/jsx/
//
// JSXElement :
//      JSXSelfClosingElement
//      JSXOpeningElement JSXChildrenopt JSXClosingElement
// 
// JSXSelfClosingElement :
//      < JSXElementName JSXAttributesopt / >
// 
// JSXOpeningElement :
//      < JSXElementName JSXAttributesopt >
//
// JSXClosingElement :
//      < / JSXElementName >
//
// JSXFragment :
//      < > JSXChildrenopt < / >
//
// JSXElementName :
//      JSXIdentifier
//      JSXNamespacedName
//      JSXMemberExpression
//
// JSXIdentifier :
//      IdentifierStart
//      JSXIdentifier IdentifierPart
//      JSXIdentifier [no WhiteSpace or Comment here] -
//
// Note
//  The grammar of JSXIdentifier is not parameterized the same way Identifier is. 
//  This means that <await /> is still a valid production when "[await]" appears during the derivation.
//
// JSXNamespacedName :
//      JSXIdentifier : JSXIdentifier
//
// JSXMemberExpression :
//      JSXIdentifier . JSXIdentifier
//      JSXMemberExpression . JSXIdentifier
//
    
namespace {

bool is_op(Token const& tok, const char* op) {
    return tok.type() == tok_operator && tok.operator_name() == op;
}

bool is_layout(Token const& tok) {
    return tok.type() == tok_newline || tok.type() == tok_indent || tok.type() == tok_desindent;
}

String token_text(Token const& tok) {
    if (tok.type() == tok_identifier || tok.type() == tok_operator) {
        return tok.identifier();
    }
    std::stringstream ss;
    Unlex             unlex;
    unlex.format(ss, tok);
    String str(ss.str().c_str());
    // Unlex may add layout around the token
    auto start = str.find_first_not_of(" \t\n");
    auto end   = str.find_last_not_of(" \t\n");
    return start == String::npos ? String() : str.substr(start, end - start + 1);
}

// Token::begin_col() relies on identifier() which is empty for punctuation tokens
int begin_col(Token const& tok) { return int(tok.end_col()) - int(token_text(tok).size()); }

// JSX whitespace rules: whitespace touching a line break is removed,
// inline whitespace is collapsed to a single space
String normalize_text(String const& text) {
    String result;
    String pending;  // whitespace between two words
    bool   started = false;

    for (char c: text) {
        if (c == ' ' || c == '\n') {
            pending += c;
            continue;
        }
        if (!pending.empty()) {
            bool has_newline = pending.find('\n') != String::npos;
            if (started || !has_newline) {
                result += ' ';
            }
            pending.clear();
        }
        result += c;
        started = true;
    }
    if (!pending.empty() && pending.find('\n') == String::npos) {
        result += ' ';
    }
    // whitespace only text that spans lines is formatting, not content
    if (!started && (text.find('\n') != String::npos || text.empty())) {
        return String();
    }
    return result;
}

}  // namespace

// <Tag attr="value" attr={expr} attr=<Elem/>> children </Tag>
// <Tag ... />
// <> children </>
ExprNode* Parser::parse_xml(Node* parent, int depth) {
    TRACE_START();

    auto xml = parent->new_object<XML>();
    start_code_loc(xml, token());

    // Opening: '<' or '<>' (lexed as a single operator)
    bool   fragment = false;
    String tag_name;
    // position of the last consumed token, used to recover whitespace from the source
    int prev_line = 0;
    int prev_end  = 0;
    auto mark     = [&]() {
        prev_line = int(token().line());
        prev_end  = int(token().end_col());
    };

    if (is_op(token(), "<>")) {
        fragment = true;
        mark();
        next_token();
    } else {
        expect_operator("<", true, xml, LOC);
        if (is_op(token(), ">")) {
            fragment = true;
            mark();
            next_token();
        }
    }

    if (!fragment) {
        if (token().type() != tok_identifier) {
            ParsingError& error = parser_kwerror(LOC, "SyntaxError", "Expected tag name after '<'");
            add_wip_expr(error, xml);
            PARSER_THROW(SyntaxError, error);
        }
        tag_name = get_identifier();
        xml->tag = tag_name;
        next_token();

        // Attributes: name=value
        // keywords are valid attribute names (<div class="a">)
        while (token().type() == tok_identifier ||
               (token().type() != tok_operator && peek_token().type() == tok_assign)) {
            Keyword attr;
            // python's keyword covers `name=value`
            start_code_loc(&attr, token());
            attr.arg = token_text(token());
            next_token();
            expect_token(tok_assign, true, xml, LOC);

            if (token().type() == tok_string) {
                attr.value = parse_constant(xml, depth + 1);
            } else if (token().type() == tok_curly) {
                next_token();
                attr.value = parse_expression(xml, depth + 1);
                expect_token('}', true, xml, LOC);
            } else if (is_op(token(), "<") || is_op(token(), "<>")) {
                attr.value = parse_xml(xml, depth + 1);
            } else {
                ParsingError& error = parser_kwerror(
                    LOC,
                    "SyntaxError",
                    "Expected attribute value: \"string\", {expression} or <element/>");
                add_wip_expr(error, xml);
                PARSER_THROW(SyntaxError, error);
            }
            end_code_loc(&attr);
            xml->attributes.push_back(attr);
        }

        // Self closing '/>'
        if (is_op(token(), "/")) {
            next_token();
            xml->self_closing = true;
            end_code_loc(xml, token());
            expect_operator(">", true, xml, LOC);
            return xml;
        }
        mark();
        expect_operator(">", true, xml, LOC);
    }

    // Children: text, {expression} or nested elements
    String text;
    auto   gap = [&](Token const& tok) {
        if (tok.line() != prev_line) {
            text += '\n';
        } else if (begin_col(tok) > prev_end) {
            text += ' ';
        }
    };
    auto flush_text = [&]() {
        String str = normalize_text(text);
        if (!str.empty()) {
            xml->children.push_back(xml->new_object<Constant>(str));
        }
        text.clear();
    };

    while (token().type() != tok_eof) {
        if (is_layout(token())) {
            next_token();
            continue;
        }

        gap(token());

        if (is_op(token(), "<") && is_op(peek_token(), "/")) {
            break;  // closing tag
        }

        if (is_op(token(), "<") || is_op(token(), "<>")) {
            flush_text();
            ExprNode* child = parse_xml(xml, depth + 1);
            xml->children.push_back(child);
            prev_line = child->end_lineno.has_value() ? child->end_lineno.value() : prev_line;
            prev_end  = child->end_col_offset.has_value() ? child->end_col_offset.value() : prev_end;
        } else if (token().type() == tok_curly) {
            flush_text();
            next_token();
            xml->children.push_back(parse_expression(xml, depth + 1));
            mark();
            expect_token('}', true, xml, LOC);
        } else {
            // Raw text, rebuilt from the tokens
            text += token_text(token());
            mark();
            next_token();
        }
    }
    flush_text();

    // Closing: '</Tag>' or '</>'
    expect_operator("<", true, xml, LOC);
    expect_operator("/", true, xml, LOC);

    if (!fragment) {
        if (token().type() != tok_identifier || get_identifier() != tag_name) {
            ParsingError& error =
                parser_kwerror(LOC,
                               "SyntaxError",
                               fmtstr("Mismatched closing tag, expected '{}' but got '{}'",
                                      tag_name,
                                      get_identifier()));
            add_wip_expr(error, xml);
            PARSER_THROW(SyntaxError, error);
        }
        next_token();
    }

    end_code_loc(xml, token());
    expect_operator(">", true, xml, LOC);
    return xml;
}

}  // namespace lython
