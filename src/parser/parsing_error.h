#ifndef LYTHON_PARSER_ERROR_H
#define LYTHON_PARSER_ERROR_H

#include "ast/nodes.h"
#include "diagnostics.h"
#include "dtypes.h"
#include "lexer/token.h"
#include "printer/error_printer.h"
#include "compatibility/compatibility.h"

namespace lython {

struct ParsingError {
    Array<int>   expected_tokens;
    Token        received_token;
    StmtNode*    stmt = nullptr;
    ExprNode*    expr = nullptr;
    Pattern*     pat  = nullptr;
    String       error_kind;
    String       message;
    CodeLocation loc;
    // the expression an error points at rather than at the node it was found in: the errors of
    // the annotation scope (the value of a type alias, the bound of a type parameter, the
    // annotations of a generic) carry the offending expression, the caret and the range of the
    // diagnostic are under it
    ExprNode*    offender = nullptr;
    Array<Token> remaining;  // Remaining token we have eaten to recover
                             // in practice we just eat all tokens until next line

    Array<Token> line;  // Line as a stream of tokens
    ParsingError(): received_token(dummy()), loc(LOC) {}

    ParsingError(Array<int> expected, Token token, CodeLocation loc_):
        expected_tokens(expected), received_token(token), loc(loc_) {}

    ParsingError(Array<int> expected, Token token, Node* obj, CodeLocation loc);
};

class ParsingException: public LythonException {
    public:
};

class EndOfFileError: public ParsingException {};

class ParsingErrorPrinter: public BaseErrorPrinter {
    public:
    ParsingErrorPrinter(std::ostream& out, class AbstractLexer* lexer = nullptr):
        BaseErrorPrinter(out, lexer)  //
    {}

    void print(ParsingError const& err);
    void print_ast(ParsingError const& error, Node* node, CommonAttributes* srcloc);
    void print_tok(ParsingError const& error, CommonAttributes* srcloc);

    // the message of the error (without its kind)
    static String message(ParsingError const& error);

    // the stable code of a parsing error: one per error kind ("E-syntax", "E-indentation", ...)
    static String code(ParsingError const& error);

    // the diagnostic of a parsing error: its code, its message, the range of the token it
    // received (the one of the node it was parsing otherwise), the file of the lexer. The
    // text of a record is not printed: the printer of the parser has the tokens of the
    // line, it prints them (`print(ParsingError const&)`)
    static Diagnostic diagnostic_of(ParsingError const& error, String const& file);

    bool with_compiler_code_loc = false;
};

class SyntaxError: public ParsingException {
    public:
    SyntaxError(String const& message = ""): msg(message) {}

    virtual const char* what() const LY_NOEXCEPT { return msg.c_str(); }

    String msg;
};

String      shortprint(Node const* node);
Node const* get_parent(Node const* parent);

void add_wip_expr(ParsingError& err, StmtNode* stmt);
void add_wip_expr(ParsingError& err, ExprNode* expr);
void add_wip_expr(ParsingError& err, Node* expr);

// Supresses newlines from a a stream
class NoNewLine: public std::basic_stringbuf<char, std::char_traits<char>, std::allocator<char>> {
    public:
    NoNewLine(std::ostream& out): out(out) {}

    virtual int sync() {
        std::string data = str();
        int         val  = int(data.size());

        // this might be too simplistic
        // what if the new line is in the middle of the expression
        for (char c: data) {
            if (c == '\n')
                continue;

            out << c;
        }
        // clear buffer
        str("");
        return val;
    }

    std::ostream& out;
};

}  // namespace lython

#endif
