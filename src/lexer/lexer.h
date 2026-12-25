#pragma once

#include <cctype>
#include <ostream>

#include "ast/nodes.h"
#include "lexer/buffer.h"
#include "lexer/token.h"
#include "utilities/trie.h"
#include "utilities/helpers.h"

#include "dtypes.h"

#include <iostream>

/*
 *  Lexer is a stream of tokens
 *
 *      TODO:   DocString support
 */

namespace lython {

struct OpConfig {
    String         operator_name;
    int            precedence       = -1;
    bool           left_associative = true;
    TokenType      type             = TokenType::tok_eof;
    BinaryOperator binarykind       = BinaryOperator::None;
    UnaryOperator  unarykind        = UnaryOperator::None;
    BoolOperator   boolkind         = BoolOperator::None;
    CmpOperator    cmpkind          = CmpOperator::None;

    operator bool() {
        return binarykind != BinaryOperator::None ||
        unarykind != UnaryOperator::None ||
        boolkind != BoolOperator::None ||
        cmpkind != CmpOperator::None 
        ;
    }
};

std::ostream& operator<<(std::ostream& out, OpConfig const& op);


Dict<String, OpConfig> const& default_precedence();
Array<OpConfig> const& all_operators();

class LexerOperators {
    public:
    LexerOperators() {
        for (auto& c: _precedence_table) {
            _operators.insert(c.first);
        }
    }

    Trie<128> const* match(int c) const { return _operators.trie().matching(c); }

    Dict<String, OpConfig> const& precedence_table() const { return _precedence_table; }

    TokenType token_type(String const& str) const { return _precedence_table.at(str).type; }

    private:
    CoWTrie<128>           _operators;
    Dict<String, OpConfig> _precedence_table = default_precedence();
};

class AbstractLexer {
    public:
    virtual ~AbstractLexer() {}

    virtual Token const& next_token() = 0;

    virtual Token const& peek_token() = 0;

    virtual Token const& token() = 0;

    virtual char peekc() const { return '\0'; }

    virtual const String& file_name() = 0;

    virtual int get_mode() const  { return 0; }
    virtual void set_mode(int mode) {}

    // number of open brackets, newlines are ignored inside them (implicit line joining).
    // The replacement fields of f-strings f"{\n x}" count as a bracket
    virtual int32 nesting() const { return 0; }
    virtual void  set_nesting(int32 n) {}

    // the source text of a line for error messages, `complete` is false when the line was
    // not read until its end
    virtual bool source_line(int line, String& out, bool& complete) { return false; }

    // record the source characters read by the lexer (f"{x = }")
    virtual void   start_capture() {}
    virtual String stop_capture() { return String(); }

    // read tokens ahead: the tokens read with next_token after `begin_lookahead` are read
    // again after `end_lookahead` (soft keywords: `match` needs a long lookahead)
    virtual void begin_lookahead() = 0;
    virtual void end_lookahead()   = 0;

    // the comments inside ( [ { are not tokens (they are dropped like the newlines of the
    // implicit line joining): they are kept here in the order of the source, the parser
    // attaches them to the elements of the brackets (Parser::take_bracket_comments)
    struct BracketComment {
        int32  line = 0;
        int32  col  = 0;  // column of the `#`
        String text;      // without the `#`
        bool   own_line = false;  // no token before it on its line
    };
    Array<BracketComment> bracket_comments;
    int32                 bracket_comments_line = 0;  // line of the last one (lookahead reads again)

    void add_bracket_comment(int32 line, int32 col, String const& text, bool own_line) {
        if (line <= bracket_comments_line) {
            return;
        }
        bracket_comments_line = line;
        bracket_comments.push_back(BracketComment{line, col, text, own_line});
    }

    // print tokens with their info
    ::std::ostream& debug_print(::std::ostream& out);

    // print out tokens as they were inputed
    ::std::ostream& print(::std::ostream& out);

    // extract a token stream into a token vector
    Array<Token> extract_token() {
        Array<Token> v;

        Token t = next_token();
        do {
            v.push_back(t);
        } while ((t = next_token()));

        v.push_back(t);  // push eof token
        return v;
    }
};

// the kind of the error of a tok_incorrect produced by the lexer: SyntaxError,
// IndentationError or TabError
String lexer_error_kind(String const& message);

class ReplayLexer: public AbstractLexer {
    public:
    ReplayLexer(Array<Token>& tokens): tokens(tokens) {
        Token& last = tokens[tokens.size() - 1];
        if (last.type() != tok_eof) {
            tokens.emplace_back(tok_eof, 0, 0);
        }
    }

    Token const& next_token() override final {
        if (i + 1 < tokens.size())
            i += 1;

        return tokens[i];
    }

    Token const& peek_token() override final {
        auto n = i + 1;

        if (n >= tokens.size())
            n = i;

        return tokens[n];
    }

    Token const& token() override final { return tokens[i]; }

    void begin_lookahead() override final { saved = i; }
    void end_lookahead() override final { i = saved; }

    const String& file_name() override {
        static String fakefile = "<replay buffer>";
        return fakefile;
    }

    ~ReplayLexer() {}

    private:
    ::std::size_t i     = 0;
    ::std::size_t saved = 0;
    Array<Token>& tokens;
};

enum class LexerMode {
    Default = 0,
    Character = 1
};

class Lexer: public AbstractLexer {
    public:
    // python's limits: nested brackets (MAXLEVEL), indentation levels (MAXINDENT)
    static constexpr int32       max_nesting            = 200;
    static constexpr std::size_t max_indentation_levels = 100;

    Lexer(AbstractBuffer& reader):
        AbstractLexer(), _reader(reader) {}

    ~Lexer() {}

    Token const& token() override final {
        if (_count == 0) {
            return next_token();
        }
        return _token;
    }

    int get_mode() const override final;
    void set_mode(int mode) override final;

    int32 nesting() const override final { return _nesting; }
    void  set_nesting(int32 n) override final { _nesting = n; }
    Token const& format_tokenizer() ;
    Token const& next_token() override;
    Token const& peek_token() override final {
        // we can only peek ahead once
        if (_buffer.size() > 0)
            return _buffer[_buffer.size() - 1];

        // Save current token a get next
        Token current_token = _token;
        _buffer.push_back(next_token());
        _token = current_token;
        return _buffer[_buffer.size() - 1];
    }

    // the lexer state is saved, the reader reads the characters again
    // (f-strings are read by the parser one character at a time)
    void begin_lookahead() override final {
        _saved.count              = _count;
        _saved.token              = _token;
        _saved.indents            = _indents;
        _saved.altindents         = _altindents;
        _saved.pending_desindents = _pending_desindents;
        _saved.line_start         = _line_start;
        _saved.buffer             = _buffer;
        _saved.fmtstr             = _fmtstr;
        _saved.nesting            = _nesting;
        _saved.quote              = _quote;
        _saved.quotes             = _quotes;
        _saved.string_prefix      = _string_prefix;
        _reader.mark();
    }

    void end_lookahead() override final {
        _count              = _saved.count;
        _token              = _saved.token;
        _indents            = _saved.indents;
        _altindents         = _saved.altindents;
        _pending_desindents = _saved.pending_desindents;
        _line_start         = _saved.line_start;
        _buffer             = _saved.buffer;
        _fmtstr             = _saved.fmtstr;
        _nesting            = _saved.nesting;
        _quote              = _saved.quote;
        _quotes             = _saved.quotes;
        _string_prefix      = _saved.string_prefix;
        _reader.rewind();
    }

    Token const& make_token(int8 t) {
        _token.reset(t, line(), col());

        // track brackets for implicit line joining, f-string braces do not count
        if (!_fmtstr) {
            if (t == '(' || t == '[' || t == '{') {
                // python's MAXLEVEL: 200 nested brackets (the replacement fields of the
                // f-strings count), the parser reports the error of the tok_incorrect
                if (_nesting >= max_nesting) {
                    _token              = Token(tok_incorrect, line(), col());
                    _token.identifier() = "too many nested parentheses";
                    _token.source()     = String(1, char(t));
                    return _token;
                }
                _nesting += 1;
            } else if ((t == ')' || t == ']' || t == '}') && _nesting > 0) {
                _nesting -= 1;
            }
        }
        return _token;
    }

    Token const& make_token(int8 t, const String& identifier) {
        _token.reset(t, line(), col());
        _token.identifier() = identifier;
        return _token;
    }

    const String& file_name() override { return _reader.file_name(); }
    char peekc() const override { return _reader.peek(); }

    bool source_line(int line, String& out, bool& complete) override {
        return _reader.source_line(line, out, complete);
    }

    void   start_capture() override { _reader.start_capture(); }
    String stop_capture() override { return _reader.stop_capture(); }

    protected:
    // `num` is what was already read: empty, or "." for a float without a leading digit (.5)
    Token const& lex_number(String num);

    int             _count = 0;
    AbstractBuffer& _reader;
    Token           _token{dummy()};
    // python's indentation stack: the column of each open block, a tab moves to the next
    // multiple of 8. `_altindents` counts a tab as 1 column, both stacks must agree or the
    // meaning of the indentation depends on the tab size (TabError)
    Array<int32>    _indents{0};
    Array<int32>    _altindents{0};
    int32           _pending_desindents = 0;
    bool            _line_start         = true;  // the next token starts a logical line
    LexerOperators  _operators;
    Array<Token>    _buffer;
    bool            _fmtstr = false;
    int32           _nesting = 0;  // number of open ( [ {
    bool            _reading_ahead = false;  // lexing the word after `is` / `not`
    char            _quote;
    int             _quotes = 0;
    String          _string_prefix;  // prefix of the next string literal (lower case): r, b, rb, u

    struct State {
        int          count = 0;
        Token        token{dummy()};
        Array<int32> indents;
        Array<int32> altindents;
        int32        pending_desindents = 0;
        bool         line_start         = true;
        Array<Token> buffer;
        bool         fmtstr  = false;
        int32        nesting = 0;
        char         quote   = 0;
        int          quotes  = 0;
        String       string_prefix;
    };
    State _saved;  // begin_lookahead

    // shortcuts

    int32 line() { return _reader.line(); }
    int32 col() { return _reader.col(); }
    void  consume() { return _reader.consume(); }
    char  peek() { return _reader.peek(); }
    bool  eof() { return _reader.eof(); }  // peek() is char(EOF) for a 0xFF byte too
    bool  empty_line() { return _reader.empty_line(); }

    // reads the indentation of a logical line, returns an indent, desindent or error token,
    // nullptr if the indentation level does not change
    Token const* lex_indentation();

    // `\` at the end of a line, the reader is on it: nullptr when the lines were joined,
    // an error token otherwise
    Token const* line_continuation();

    // close the innermost block without a desindent in the source (interactive console)
    void close_block() {
        if (_indents.size() > 1) {
            _indents.pop_back();
            _altindents.pop_back();
        }
    }

    char nextc() {
        _reader.consume();
        return _reader.peek();
    }

    // f"", r"", b"", u"", rb"", br"", fr"", rf"" (any case)
    static bool is_string_prefix(String const& name) {
        if (name.empty() || name.size() > 2) {
            return false;
        }
        String lower;
        for (char c: name) {
            lower.push_back(char(::std::tolower((unsigned char)c)));
        }
        return lower == "f" || lower == "r" || lower == "b" || lower == "u" || lower == "rb" ||
               lower == "br" || lower == "fr" || lower == "rf";
    }

    // what characters are allowed in identifiers (`c` is the next character)
    bool is_identifier(char c) {
        return ::std::isalnum((unsigned char)c) || c == '_' || (!eof() && (unsigned char)c >= 0x80);
    }
};

}  // namespace lython
