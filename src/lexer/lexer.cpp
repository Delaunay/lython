#include "lexer.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "unlex.h"
#include "utilities/strings.h"
#include "lexer/literals.h"
#include "utilities/unicode.h"

namespace lython {

static const char* indentation_mismatch = "unindent does not match any outer indentation level";
static const char* inconsistent_tabs    = "inconsistent use of tabs and spaces in indentation";
static const char* too_deep_indentation = "too many levels of indentation";
static const char* line_continuation_char = "unexpected character after line continuation character";
static const char* line_continuation_eof  = "unexpected EOF while parsing";

Array<OpConfig> const& all_operators() {
    // clang-format off
    static Array<OpConfig> ops = {
        // Predecence, Left Associative, is_binary, is_bool, can_be_unary, kind
        //
        // Precedence follows python, higher binds tighter
        //    or 3, and 4, not 5, comparisons 6, | 7, ^ 8, & 9, << >> 10,
        //    + - 11, * / // % 12, unary + - ~ 13, ** 14
        // Arithmetic
        {"+",       11, true , tok_operator, BinaryOperator::Add, UnaryOperator::UAdd},
        {"-",       11, true , tok_operator, BinaryOperator::Sub, UnaryOperator::USub},
        {"%",       12, true , tok_operator, BinaryOperator::Mod},
        {"*",       12, true , tok_operator, BinaryOperator::Mult},
        {"**",      14, false, tok_operator, BinaryOperator::Pow},
        {"/",       12, true , tok_operator, BinaryOperator::Div},
        {"//",      12, true , tok_operator, BinaryOperator::FloorDiv},
        // a @ b, also the decorators at the start of a statement
        {"@",       12, true , tok_operator, BinaryOperator::MatMult},
        {".*",      12, true , tok_operator, BinaryOperator::EltMult},
        {"./",      12, true , tok_operator, BinaryOperator::EltDiv},
        //*/ Shorthand
        {"+=",      50, true , tok_augassign, BinaryOperator::Add},
        {"-=",      50, true , tok_augassign, BinaryOperator::Sub},
        {"*=",      50, true , tok_augassign, BinaryOperator::Mult},
        {"/=",      50, true , tok_augassign, BinaryOperator::Div},
        {"%=",      50, true , tok_augassign, BinaryOperator::Mod},
        {"**=",     50, true , tok_augassign, BinaryOperator::Pow},
        {"//=",     50, true , tok_augassign, BinaryOperator::FloorDiv},
        {"@=",      50, true , tok_augassign, BinaryOperator::MatMult},
        {"&=",      50, true , tok_augassign, BinaryOperator::BitAnd},
        {"|=",      50, true , tok_augassign, BinaryOperator::BitOr},
        {"^=",      50, true , tok_augassign, BinaryOperator::BitXor},
        {"<<=",     50, true , tok_augassign, BinaryOperator::LShift},
        {">>=",     50, true , tok_augassign, BinaryOperator::RShift},
        //*/
        // Assignment
        {"=",       50, true , tok_assign},
        // Logic
        {"~",       13, true , tok_operator, BinaryOperator::None, UnaryOperator::Invert},
        {"<<",      10, true , tok_operator, BinaryOperator::LShift},
        {">>",      10, true , tok_operator, BinaryOperator::RShift},
        {"^",        8, true , tok_operator, BinaryOperator::BitXor},
        {"&",        9, true , tok_operator, BinaryOperator::BitAnd},
        {"and",      4, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::And},
        {"|",        7, true , tok_operator, BinaryOperator::BitOr},
        {"or",       3, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::Or},
        {"!",        5, true , tok_operator, BinaryOperator::None, UnaryOperator::Not},
        {"not",      5, true , tok_operator, BinaryOperator::None, UnaryOperator::Not},
        // Comparison
        {"==",       6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::Eq},
        {"!=",       6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::NotEq},
        {">=",       6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::GtE},
        {"<=",       6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::LtE},
        {">",        6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::Gt},
        {"<",        6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::Lt},
        // membership
        {"in",       6, true , tok_in      , BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::In},
        {"not in",   6, true , tok_in      , BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::NotIn},
        // identity
        {"is",       6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::Is},
        {"is not",   6, true , tok_operator, BinaryOperator::None, UnaryOperator::None, BoolOperator::None, CmpOperator::IsNot},
        // Not an operator but we use same data structure for parsing
        {"->",      10, false, tok_arrow},
        {":=",      10, false, tok_walrus},
        {":",       10, false, (TokenType)':'},
        {".",       60, true , tok_dot},
        {"...",     60, true , tok_ellipsis}
    };
    // clang-format on
    return ops;
}

std::ostream& operator<<(std::ostream& out, OpConfig const& op) {
        return out << to_string(op.type) << "(pred: " << op.precedence << ") "
            << "(binary: " << int(op.binarykind) << ") "
            << "(unary: " << int(op.unarykind) << ") "
            << "(bool: " << int(op.boolkind) << ") "
            << "(cmp: " << int(op.cmpkind) << ") ";
    }

Dict<String, OpConfig> _make_op_dict() {
    Dict<String, OpConfig> ops;
    for(auto const& op: all_operators()) {
        ops[op.operator_name] = op;
    }
    return ops;
}

Dict<String, OpConfig> const& default_precedence() 
{    
    static Dict<String, OpConfig> val = _make_op_dict();
    return val;
}

// The words that are not names: the word operators (is, not, in, and, or) and the keywords. A
// table by length and first character instead of two lookups in String keyed tables per name
// (most names are not words: they are rejected by their length or their first character)
struct LexerWord {
    std::string     name;
    OpConfig const* op      = nullptr;  // a word operator (default_precedence)
    int8            keyword = 0;        // else a keyword (keywords())
};

static constexpr std::size_t max_word_size = 8;  // continue, nonlocal

struct LexerWords {
    std::vector<LexerWord> buckets[max_word_size + 1][128];
};

static LexerWords const& lexer_words() {
    static LexerWords* words = []() {
        LexerWords* table = new LexerWords();
        auto        add   = [&](std::string const& name, OpConfig const* op, int8 keyword) {
            if (name.empty() || name.size() > max_word_size || (unsigned char)name[0] >= 128) {
                return;
            }
            for (LexerWord const& word: table->buckets[name.size()][(unsigned char)name[0]]) {
                if (word.name == name) {
                    return;  // the operators come first: `not` is an operator, not tok_not
                }
            }
            table->buckets[name.size()][(unsigned char)name[0]].push_back(LexerWord{name, op, keyword});
        };
        for (auto const& item: default_precedence()) {
            bool word = std::all_of(item.first.begin(), item.first.end(), [](char c) {
                return std::isalpha((unsigned char)c) != 0;
            });
            if (word) {
                add(std::string(item.first.c_str()), &item.second, 0);
            }
        }
        for (auto const& item: keywords()) {
            add(std::string(item.first.c_str()), nullptr, int8(item.second));
        }
        return table;
    }();
    return *words;
}

static LexerWord const* find_word(String const& identifier) {
    std::size_t size = identifier.size();
    if (size == 0 || size > max_word_size || (unsigned char)identifier[0] >= 128) {
        return nullptr;
    }
    for (LexerWord const& word: lexer_words().buckets[size][(unsigned char)identifier[0]]) {
        if (std::memcmp(word.name.data(), identifier.data(), size) == 0) {
            return &word;
        }
    }
    return nullptr;
}

std::ostream& AbstractLexer::debug_print(std::ostream& out) 
{
    Token t = next_token();
    int   k = 1;
    do {
        out << fmt::format("{:4}", k) << "  ";
        t.debug_print(out) << std::endl;
        k += 1;
    } while ((t = next_token()));

    out << fmt::format("{:4}", k) << "  ";
    t.debug_print(out) << std::endl;  // eof

    return out;
}

// print out tokens as they were inputed
std::ostream& AbstractLexer::print(std::ostream& out) {

    Token t = next_token();
    Unlex unlex;

    do {
        unlex.format(out, t);
    } while ((t = next_token()));

    // send eof for reset
    unlex.format(out, t);

    return out;
}

int Lexer::get_mode() const {
    return int(_fmtstr);
}

void Lexer::set_mode(int mode) {
    _fmtstr = mode > 0;
    if (_fmtstr) {
        // the parser reads the f-string itself
        _string_prefix.clear();
    }
}

Token const& Lexer::format_tokenizer() {
    char c = peek();
    if (eof()) {
        return make_token(tok_eof);
    }
    nextc();
    return make_token(c);
}


Token const& Lexer::lex_number(String num) {
    //  decimal 1_000, 0x1F 0o17 0b101, float 1.5 .5 1e20 1.5E-3, imaginary 2j 1.5j
    char      c     = peek();
    TokenType ntype = tok_int;

    auto read_digits = [&](bool hex) {
        while (c == '_' || (hex ? std::isxdigit((unsigned char)c) : std::isdigit((unsigned char)c))) {
            num.push_back(c);
            c = nextc();
        }
    };

    if (num == ".") {
        // .5
        ntype = tok_float;
        read_digits(false);
    } else {
        if (c == '0') {
            num.push_back(c);
            c = nextc();

            if (c == 'x' || c == 'X' || c == 'o' || c == 'O' || c == 'b' || c == 'B') {
                num.push_back(c);
                c = nextc();
                read_digits(true);
                return make_token(tok_int, num);
            }
        }

        read_digits(false);

        if (c == '.') {
            ntype = tok_float;
            num.push_back(c);
            c = nextc();
            read_digits(false);
        }
    }

    if (c == 'e' || c == 'E') {
        ntype = tok_float;
        num.push_back(c);
        c = nextc();
        if (c == '+' || c == '-') {
            num.push_back(c);
            c = nextc();
        }
        read_digits(false);
    }

    if (c == 'j' || c == 'J') {
        ntype = tok_imaginary;
        num.push_back(c);
        c = nextc();
    }

    return make_token(ntype, num);
}

String lexer_error_kind(String const& message) {
    if (message == indentation_mismatch) {
        return "IndentationError";
    }
    if (message == inconsistent_tabs) {
        return "TabError";
    }
    if (message == too_deep_indentation) {
        return "IndentationError";
    }
    return "SyntaxError";
}

// Explicit line joining: a `\` followed by a newline joins the line with the next one,
// no newline token is produced. A `\` followed by anything else or by the end of the file is
// an error (SyntaxError)
Token const* Lexer::line_continuation() {
    consume();  // the backslash
    int32 err_line = line();
    int32 err_col  = col();

    // the token is printed back as the `\`, its column is moved by one so the `^` of the
    // error is under the character after the `\` like python
    auto error = [&](const char* message) -> Token const* {
        _token              = Token(tok_incorrect, err_line, err_col + 1);
        _token.identifier() = message;
        _token.source()     = "\\";
        return &_token;
    };

    char c = peek();
    if (eof()) {
        return error(line_continuation_eof);
    }
    if (c == '\r') {
        c = nextc();
        if (c != '\n') {
            // a lone carriage return is a newline for python
            return eof() ? error(line_continuation_eof) : nullptr;
        }
    }
    if (c != '\n') {
        return error(line_continuation_char);
    }
    consume();
    if (eof()) {
        return error(line_continuation_eof);
    }
    return nullptr;
}

// Indentation like python: spaces count for 1 column, a tab moves to the next multiple of 8
// and a form feed resets the column. A line indented deeper than its block opens a new one
// (indent), a line indented less closes blocks (one desindent each) until a block at the same
// column, there must be one: `if x:\n    a\n  b` is an IndentationError.
// The indentation is also measured with tabs of 1 column, the comparisons must give the same
// result with both sizes: `if x:\n\ta\n        b` is a TabError.
// Blank lines and lines with only a comment do not change the indentation.
Token const* Lexer::lex_indentation() {
    int32 column    = 0;
    int32 altcolumn = 0;
    // python: the indentation cannot be split over several lines, the column of the first
    // backslash ending a line with only white space is the indentation (unless it is 0)
    int32 contcolumn = 0;
    char  c          = peek();

    while (!eof()) {
        if (c == ' ') {
            column += 1;
            altcolumn += 1;
        } else if (c == '\t') {
            column = (column / 8 + 1) * 8;
            altcolumn += 1;
        } else if (c == '\f') {
            column    = 0;
            altcolumn = 0;
        } else if (c == '\\') {
            contcolumn = contcolumn != 0 ? contcolumn : column;
            if (Token const* err = line_continuation()) {
                return err;
            }
            c = peek();
            continue;
        } else if (c != '\r') {
            break;
        }
        c = nextc();
    }

    if (eof() || c == '\n' || c == tok_comment) {
        return nullptr;
    }

    if (contcolumn != 0) {
        column    = contcolumn;
        altcolumn = contcolumn;
    }

    auto error = [&](const char* message) -> Token const* {
        // the error is on the first token of the line, the parser skips the line
        make_token(tok_incorrect, message);
        return &_token;
    };

    int32 top    = _indents.back();
    int32 alttop = _altindents.back();

    if (column == top) {
        if (altcolumn != alttop) {
            return error(inconsistent_tabs);
        }
        return nullptr;
    }

    if (column > top) {
        if (altcolumn <= alttop) {
            return error(inconsistent_tabs);
        }
        // python's MAXINDENT: 100 levels (the first one is the column 0)
        if (_indents.size() >= max_indentation_levels) {
            return error(too_deep_indentation);
        }
        _indents.push_back(column);
        _altindents.push_back(altcolumn);
        return &make_token(tok_indent);
    }

    // dedent: find the block at the same column
    std::size_t level = _indents.size() - 1;
    while (level > 0 && column < _indents[level]) {
        level -= 1;
    }
    if (column != _indents[level]) {
        return error(indentation_mismatch);
    }
    if (altcolumn != _altindents[level]) {
        return error(inconsistent_tabs);
    }

    int32 closed = int32(_indents.size() - 1 - level);
    _indents.resize(level + 1);
    _altindents.resize(level + 1);
    _pending_desindents = closed - 1;
    return &make_token(tok_desindent);
}

Token const& Lexer::next_token() {
    _count += 1;

    // if we peeked ahead return that one
    if (_buffer.size() > 0) {
        _token = _buffer[_buffer.size() - 1];
        _buffer.pop_back();
        return _token;
    }

    if (_fmtstr) {
        return format_tokenizer();
    }

    // a dedent closing several blocks
    if (_pending_desindents > 0) {
        _pending_desindents -= 1;
        return make_token(tok_desindent);
    }

    char c = peek();

    // Implicit line joining: newlines and indentation inside ( [ { are ignored
    //
    //  x = [1,
    //       2]
    //
    while (_nesting > 0 && (c == '\n' || c == ' ' || c == '\t' || c == '\r' || c == '\\')) {
        if (c == '\\') {
            if (Token const* err = line_continuation()) {
                return *err;
            }
            c = peek();
            continue;
        }
        c = nextc();
    }

    // newline
    if (c == '\n') {
        // the next line starts a new logical line: its indentation is read
        _line_start = true;
        consume();
        return make_token(tok_newline);
    }

    // Indentation
    // --------------------------------
    if (_line_start) {
        _line_start = false;
        if (Token const* tok = lex_indentation()) {
            return *tok;
        }
        c = peek();
    }

    if (eof())
        return make_token(tok_eof);

    // remove white space, join the lines ending with a backslash
    while (c == ' ' || c == '\t' || c == '\r' || c == '\\') {
        if (c == '\\') {
            if (Token const* err = line_continuation()) {
                return *err;
            }
            c = peek();
            continue;
        }
        c = nextc();
    }

    // trailing white space: let the newline / eof logic handle it
    if (c == '\n' || eof()) {
        return next_token();
    }

    // Identifiers
    // -----------
    // like python, any non ASCII character (utf8 bytes >= 0x80) can start an identifier,
    // identifiers with non ASCII characters are then checked (XID_Start XID_Continue*)
    // and NFKC normalized: `é = 1`, `ﬁ` is `fi`, `€ = 1` is an invalid character
    if (std::isalpha((unsigned char)c) || c == '_' || (!eof() && (unsigned char)c >= 0x80)) {
        String identifier;
        bool   ascii = (unsigned char)c < 0x80;

        identifier.push_back(c);

        while (is_identifier(c = nextc())) {
            ascii = ascii && (unsigned char)c < 0x80;
            identifier.push_back(c);
        }

        if (!ascii) {
            String error = identifier_error(identifier);
            if (!error.empty()) {
                make_token(tok_incorrect, error);
                _token.source() = identifier;
                return _token;
            }
        }

        // where the identifier ends (before a token is read ahead)
        int32 end_line = line();
        int32 end_col  = col();

        LexerWord const* word = find_word(identifier);

        // is it a string operator (is, not, in, and, or) ?
        if (word != nullptr && word->op != nullptr) {
            {
                OpConfig const& conf = *word->op;
                Token           tok  = dummy();

                // combine is not & not in right now; the word read ahead is not combined
                // itself (`not not not x` would recurse once per word, `is not in` and
                // `not not in` are invalid anyway)
                if ((identifier == "is" || identifier == "not") && !_reading_ahead) {
                    _reading_ahead = true;
                    tok            = next_token();
                    _reading_ahead = false;
                } else {
                    return make_token(conf.type, identifier);
                }

                // the token ends where its last word ends, not after the token read ahead
                if ((identifier == "is" && tok.operator_name() == "not") ||
                    (identifier == "not" && tok.operator_name() == "in")) {
                    _token              = Token(conf.type, tok.line(), tok.end_col());
                    _token.identifier() = identifier + " " + tok.operator_name();
                    return _token;
                }

                _buffer.push_back(tok);
                _token              = Token(conf.type, end_line, end_col);
                _token.identifier() = identifier;
                return _token;
            }
        }

        // is it a keyword ?
        if (word != nullptr && word->op == nullptr) {
            return make_token(word->keyword);
        }

        // string prefix: f"", r"", b"", rb"", fr"", ...
        if ((peek() == '"' || peek() == '\'') && is_string_prefix(identifier)) {
            String prefix;
            bool   fmt = false;
            for (char p: identifier) {
                char lower = char(::std::tolower((unsigned char)p));
                fmt        = fmt || lower == 'f';
                prefix.push_back(lower);
            }
            // f-strings are read by the parser one character at a time (it switches to
            // the character mode), the lexer alone reads them as a single string token
            _string_prefix = prefix;
            return make_token(tok_formatstr, identifier);
        }

        // then it must be an identifier
        // the keywords are not normalized (python: `ｉｆ` is the identifier `if`)
        if (!ascii) {
            // keep the identifier as written for its size in the source
            make_token(tok_identifier, nfkc_identifier(identifier));
            _token.source() = identifier;
            return _token;
        }
        return make_token(tok_identifier, identifier);
    }

    // Operators
    // -----------------------------------------------
    // c is not alpha num
    {
        auto next = _operators.match(c);
        if (next != nullptr) {
            String op;
            op.reserve(6);
            auto prev = next;

            while (next != nullptr) {
                op.push_back(c);
                c    = nextc();
                prev = next;
                next = prev->matching(c);
            }

            // float without a leading digit: .5 .5e3 .5j
            if (op == "." && std::isdigit((unsigned char)c)) {
                return lex_number(op);
            }

            if (prev->leaf()) {
                auto result = default_precedence().find(op);
                if (result != default_precedence().end()) {
                    OpConfig const& conf = result->second;
                    return make_token(conf.type, op);
                }
            }

            // the walk stopped on a prefix that is not an operator (`..` of `...` in
            // `from ..pkg import x`): split what was read into the longest operators
            Array<Token> parts;
            std::size_t  i = 0;
            while (i < op.size()) {
                std::size_t len = op.size() - i;
                for (; len > 0; len--) {
                    if (default_precedence().count(op.substr(i, len)) > 0) {
                        break;
                    }
                }
                if (len == 0) {
                    break;
                }
                String          piece = op.substr(i, len);
                OpConfig const& conf  = default_precedence().at(piece);
                i += len;

                Token tok(conf.type, line(), col() - int32(op.size() - i));
                tok.identifier() = piece;
                parts.push_back(tok);
            }
            if (i == op.size() && !parts.empty()) {
                // _buffer is a stack: the next token is at the back
                for (std::size_t k = parts.size() - 1; k > 0; k--) {
                    _buffer.push_back(parts[k]);
                }
                _token = parts[0];
                return _token;
            }
        }
    }

    // Numbers
    // -----------------------------------------------
    if (std::isdigit((unsigned char)c)) {
        return lex_number(String());
    }

    // Strings
    // --------------------------------------------------

    // Regular string
    // --------------
    //  The token holds the decoded value (escapes processed) except for raw strings.
    //  Unterminated strings and malformed escapes give a tok_incorrect holding the error
    if (c == '"' || c == '\'') {
        char      quote  = c;
        String    prefix = _string_prefix;
        bool      raw    = prefix.find('r') != String::npos;
        bool      bytes  = prefix.find('b') != String::npos;
        bool      fstr   = prefix.find('f') != String::npos;
        int       fields = 0;  // f-string: number of open replacement fields `{`
        String    body;
        TokenType tok    = tok_string;
        _string_prefix.clear();

        // the literal as written, kept for the printers and the error messages
        auto literal = [&](TokenType type, String const& value, String const& source) -> Token const& {
            make_token(type, value);
            _token.source() = source;
            return _token;
        };

        String open(1, quote);

        c = nextc();
        if (c == quote) {
            c = nextc();
            if (c != quote) {
                // empty string
                return literal(tok_string, body, open + open);
            }
            tok = tok_docstring;
            c   = nextc();
            open = String(3, quote);
        }

        bool triple = tok == tok_docstring;
        while (true) {
            // f"{\n x}": newlines are allowed inside the replacement fields
            if (eof() || (c == '\n' && !triple && fields == 0)) {
                return literal(tok_incorrect,
                               triple ? "unterminated triple-quoted string literal"
                                      : "unterminated string literal",
                               open + body);
            }

            if (c == '\\') {
                body.push_back(c);
                c = nextc();
                if (eof()) {
                    continue;
                }
                body.push_back(c);
                c = nextc();
                continue;
            }

            if (fstr && c == '{') {
                body.push_back(c);
                c = nextc();
                if (c == '{' && fields == 0) {
                    body.push_back(c);  // `{{` escape
                    c = nextc();
                } else {
                    fields += 1;
                }
                continue;
            }

            if (fstr && c == '}' && fields > 0) {
                fields -= 1;
                body.push_back(c);
                c = nextc();
                continue;
            }

            // f"{d["k"]}": a string inside a replacement field, it can reuse the quote
            if (fields > 0 && (c == '"' || c == '\'')) {
                char inner = c;
                body.push_back(c);
                c = nextc();
                while (c != inner && !eof() && c != '\n') {
                    if (c == '\\') {
                        body.push_back(c);
                        c = nextc();
                    }
                    body.push_back(c);
                    c = nextc();
                }
                if (c == inner) {
                    body.push_back(c);
                    c = nextc();
                }
                continue;
            }

            if (c == quote) {
                if (!triple) {
                    consume();
                    break;
                }

                int count = 0;
                while (c == quote && count < 3) {
                    count += 1;
                    c = nextc();
                }
                if (count == 3) {
                    break;
                }
                body.append(std::size_t(count), quote);
                continue;
            }

            body.push_back(c);
            c = nextc();
        }

        String source = open + body + open;
        String value;

        // like python, the whole file must be valid utf-8, string literals included
        String error = utf8_error(body);
        if (!error.empty()) {
            return literal(tok_incorrect, error, source);
        }

        if (bytes) {
            if (raw) {
                for (char b: body) {
                    if ((unsigned char)(b) >= 0x80) {
                        return literal(
                            tok_incorrect, "bytes can only contain ASCII literal characters", source);
                    }
                }
                return literal(tok, body, source);
            }
            if (!unescape_bytes(body, value, error)) {
                return literal(tok_incorrect, error, source);
            }
            return literal(tok, value, source);
        }

        // the parser decodes the literal parts of f-strings
        if (raw || fstr) {
            return literal(tok, body, source);
        }

        if (!unescape_string(body, value, error)) {
            return literal(tok_incorrect, error, source);
        }
        return literal(tok, value, source);
    }

    c = peek();
    if (c == tok_comment) {
        String comment;
        comment.reserve(128);
        int32 comment_line = line();
        int32 comment_col  = col();

        // eat the comment token
        c = nextc();

        // eat all characters until the newline
        while (c != '\n' && !eof()) {
            comment.push_back(c);
            c = nextc();
        };

        // like python, the whole file must be valid utf-8, comments included
        String error = utf8_error(comment);
        if (!error.empty()) {
            make_token(tok_incorrect, error);
            _token.source() = "#" + comment;
            return _token;
        }

        // inside ( [ { the comment is not a token, it is dropped like the newline after it
        // (`f(1,  # c\n 2)`): the parser takes it from `bracket_comments`
        if (_nesting > 0) {
            // `_token` is the token before the comment
            add_bracket_comment(comment_line, comment_col, comment, _token.line() < comment_line);
            return next_token();
        }

        return make_token(tok_comment, comment);
    }

    // get next char
    c = peek();
    consume();

    if (c > 0) {
        return make_token(c);
    }
    return make_token(tok_incorrect);
}

}  // namespace lython
