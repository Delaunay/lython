#include "parser/parser.h"
#include "diagnostics.h"
#include "utilities/recursion.h"
#include "lexer/literals.h"
#include "utilities/unicode.h"
#include "utilities/printing.h"
#include "utilities/guard.h"
#include "utilities/strings.h"

#define TRACE_START2(tok) \
    kwtrace_start((this->parsinglog),         \
        depth, "{}: {} - `{}`", to_string(tok.type()).c_str(), tok.type(), tok.identifier())

#define TRACE_END2(tok) kwtrace_end((this->parsinglog), depth, "{}: {}", to_string(tok.type()).c_str(), tok.type())

#define TRACE_START() TRACE_START2(token())

#define TRACE_END() TRACE_END2(token())

#define MAYBE_COMMENT(obj, attr)                        \
    if (token().type() == tok_comment) {                \
        (obj)->attr = parse_comment(parent, depth + 1); \
    }

namespace lython {

// whether a code is already in the list of the options (Array has no `contains`)
template <typename T>
static bool in_list(Array<T> const& list, String const& value) {
    for (T const& item: list) {
        if (item == value) {
            return true;
        }
    }
    return false;
}

// counts the nesting of a recursive parsing function (Parser::expression_depth, nesting_depth)
struct ParserDepthGuard {
    int& depth;
    ParserDepthGuard(int& depth): depth(depth) { depth += 1; }
    ~ParserDepthGuard() { depth -= 1; }
};


#define SHOW_TOK(parser, tok) kwerror((parser->parsinglog), "{}", str(tok));

// Reduce the number of dynamic alloc
// but debug info is not kept for the nodes
// `open_line`: the line of the opening bracket (-1: `a, b` without brackets)
template <typename Literal>
ExprNode* parse_literal(
    Parser* parser, Node* parent, ExprNode* child, char kind, int depth, int open_line = -1);

template <typename Comp>
ExprNode* parse_comprehension(Parser* parser, Node* parent, ExprNode* child, char kind, int depth);

bool is_star(Token const& tok);
bool is_starstar(Token const& tok);

StmtNode* not_implemented_stmt(Node* parent) { return parent->new_object<NotImplementedStmt>(); }

ExprNode* not_implemented_expr(Node* parent) { return parent->new_object<NotImplementedExpr>(); }

ExprNode* not_allowed_expr(Node* parent) { return parent->new_object<NotAllowedEpxr>(); }

void Parser::start_code_loc(CommonAttributes* target, Token const& tok) {
    target->col_offset = tok.begin_col();
    target->lineno     = tok.line();
}

// the ids of the nodes are handed out by their construction (Node, src/ast/nodes.h), every node
// of a module is made by the parser with parent->new_object<T>() except the module itself
// (Parser::parse_module numbers it). Nothing else is needed here: a node keeps its id when it is
// moved to another parent (GCObject::move), when a display is merged into it (parse_strings)
// or when its location is copied from the one it was written inside of (start_from)
void Parser::end_code_loc(CommonAttributes* target, Token const& tok) {
    target->end_col_offset = tok.end_col();
    target->end_lineno = tok.line();
}
void Parser::end_code_loc(CommonAttributes* target) {
    target->end_col_offset = _last_token.end_col();
    target->end_lineno     = _last_token.line();
}
void Parser::start_from(CommonAttributes* target, CommonAttributes const* node) {
    if (node == nullptr) {
        return;
    }
    auto it = _parens.find(node);
    if (it != _parens.end()) {
        target->lineno     = it->second.lineno;
        target->col_offset = it->second.col_offset;
        return;
    }
    target->lineno     = node->lineno;
    target->col_offset = node->col_offset;
}
void Parser::end_from(CommonAttributes* target, CommonAttributes const* node) {
    if (node == nullptr) {
        return;
    }
    auto it = _parens.find(node);
    if (it != _parens.end()) {
        target->end_lineno     = it->second.end_lineno;
        target->end_col_offset = it->second.end_col_offset;
        return;
    }
    target->end_lineno     = node->end_lineno;
    target->end_col_offset = node->end_col_offset;
}
void Parser::set_parenthesized(CommonAttributes const* node, Token const& open) {
    // called after the closing parenthesis was consumed: ((a)) keeps the outer ones
    _parens[node] = Extent{open.line(), open.begin_col(), _last_token.line(), _last_token.end_col()};
}

int Parser::start_line(CommonAttributes const* node) const {
    if (node == nullptr) {
        return -1;
    }
    auto it = _parens.find(node);
    if (it != _parens.end()) {
        return it->second.lineno;
    }
    return node->lineno;
}

static Comment* new_bracket_comment(Node* owner, AbstractLexer::BracketComment const& cmt) {
    Comment* com        = owner->new_object<Comment>();
    com->comment        = cmt.text;
    com->lineno         = cmt.line;
    com->col_offset     = cmt.col;
    com->end_lineno     = cmt.line;
    com->end_col_offset = cmt.col + 1 + int(cmt.text.size());
    com->own_line       = cmt.own_line;
    return com;
}

void Parser::take_bracket_comments(Node*             owner,
                                   int               open_line,
                                   Array<int> const& starts,
                                   Array<Comment*>&  out) {
    auto& pending = _lex.bracket_comments;
    // the replacement fields of an f-string are printed on one line: their comments become
    // comment lines
    if (pending.empty() || open_line < 0 || !fstring_fields.empty()) {
        return;
    }

    // a comment ends its line: the ones before the current token are on an earlier line, the
    // ones on the line of the opening bracket are after it
    int  end_line = token().line();
    auto keep     = pending.begin();
    for (auto it = pending.begin(); it != pending.end(); ++it) {
        if (it->line < open_line || it->line >= end_line) {
            if (keep != it) {
                *keep = std::move(*it);
            }
            ++keep;
            continue;
        }

        // the element starting last before the comment (the printed order can differ from
        // the source: `f(a=1, *b)` prints `*b` first)
        int element = -1;
        int best    = -1;
        for (int i = 0; i < int(starts.size()); i++) {
            if (starts[i] >= 0 && starts[i] <= it->line && starts[i] >= best) {
                best    = starts[i];
                element = i;
            }
        }

        Comment* com = new_bracket_comment(owner, *it);
        com->element = element;
        out.push_back(com);
    }
    pending.erase(keep, pending.end());
}

void Parser::statement_bracket_comments(Node* parent, int col, Array<StmtNode*>& out) {
    auto& pending = _lex.bracket_comments;
    int   line    = token().line();

    while (!pending.empty() && pending.front().line < line) {
        Expr* stmt           = parent->new_object<Expr>();
        Comment* com         = new_bracket_comment(stmt, pending.front());
        stmt->value          = com;
        stmt->lineno         = com->lineno;
        stmt->col_offset     = col;
        stmt->end_lineno     = com->end_lineno;
        stmt->end_col_offset = com->end_col_offset;
        com->col_offset      = col;
        pending.erase(pending.begin());
        out.push_back(stmt);
    }
}

void Parser::flush_bracket_comments(Node* parent, int col, bool all) {
    auto& pending = _lex.bracket_comments;
    int   line    = token().line();

    while (!pending.empty() && (all || pending.front().line < line)) {
        Expr* stmt          = parent->new_object<Expr>();
        Comment* com        = new_bracket_comment(stmt, pending.front());
        stmt->value         = com;
        stmt->lineno        = com->lineno;
        stmt->col_offset    = col;
        stmt->end_lineno    = com->end_lineno;
        stmt->end_col_offset = com->end_col_offset;
        com->col_offset     = col;
        pending.erase(pending.begin());

        // in the order of the source, with the comment lines read before the statement
        auto pos = std::upper_bound(
            _pending_comments.begin(),
            _pending_comments.end(),
            stmt,
            [](StmtNode const* a, StmtNode const* b) { return a->lineno < b->lineno; });
        _pending_comments.insert(pos, stmt);
    }
}

#define PARSER_THROW(T, err) throw T(err.message)

// Helpers
// ---------------------------------------------

void Parser::ensure_valid() {
    if (has_errors()) {
        throw ParsingException();
    }
}

// the file name without its extension (`a/b.py` gives `b`)
static String without_extension(String const& path) {
    std::size_t dot = path.find_last_of('.');
    return dot != String::npos && dot > 0 ? path.substr(0, dot) : path;
}

// the module is named after the file it is read from; the importer names the modules it reads
// itself (ImportLib names them after the name it imported), the embedding names the ones it gives
Module* Parser::parse_module() {
    // the nodes of the module are numbered from 1 (see NodeIds), the module itself included
    NodeIds::begin();
    // the module is made with `new`, not with new_object: its id is given to it directly
    Module* module   = new Module(NodeIds::next());
    module->class_id = meta::type_id<Module>();

    // the `# lython:` pragma of the file is read off the leading comments before the parse: the
    // mode it names is the mode of the analysis of this module (docs/mode.rst), unless the command
    // line named one -- the command line is the last rung of the dial and wins over the pragma.
    // The comments of the module are read again after it (the docstring is a pragma too)
    if (!options.mode_from_command_line) {
        ::lython::Mode pragma;
        if (Parser::pragma_mode(leading_comments(), pragma)) {
            options.mode = pragma;
        }
    }

    // the sequence is closed whatever happens: the nodes of a module that failed to parse
    // keep their ids, the ones built after the parse (by the passes) get none
    struct CloseIds {
        ~CloseIds() { NodeIds::end(); }
    } close_ids;

    // the module is named after the file it is read from: `a/b.py` is `a.b`, `a/__init__.py` is
    // the package `a` (Module::name / Module::package, the relative imports and `__name__`). A
    // file given to the compiler by hand (`<stdin>`, `<test>`) is not named: it is no package
    String path(_lex.file_name().c_str());
    if (!path.empty() && path[0] != '<') {
        std::size_t slash = path.find_last_of('/');
        if (slash == String::npos) {
            module->name = without_extension(path);
        } else {
            String directory = path.substr(0, slash);
            String file      = without_extension(path.substr(slash + 1));
            module->name     = file == "__init__" ? directory : directory + "." + file;
            std::replace(std::begin(module->name), std::end(module->name), '/', '.');
            std::replace(std::begin(module->name), std::end(module->name), '\\', '.');
        }
        // the package of a relative import: the module of the directory holding the file
        module->package = module->name;
        std::size_t dot = module->package.find_last_of('.');
        module->package = dot != String::npos ? module->package.substr(0, dot) : String();
    }

    parse_to_module(module);
    // the statements of the body that hold the leading comments: the pragma of the file is read
    // off them here (parse_body moves the comments it read into the body)
    module_leading_comments = module->body;
    // the pragma of the docstring (a comment before the docstring was read above): the mode it
    // names wins over the one of the leading comments
    if (!options.mode_from_command_line) {
        ::lython::Mode doc_pragma;
        if (module->docstring.has_value() &&
            Parser::pragma_mode(String(module->docstring.value().data(),
                                       module->docstring.value().size()),
                                doc_pragma)) {
            options.mode = doc_pragma;
        }
    }
    read_pragma(module);
    return module;
}

// ---------------------------------------------
// The `# lython:` pragma of a file (docs/mode.rst)
// ---------------------------------------------

// One pragma line: `# lython: mode=gradual`, `# lython: features=xml,ifexp`,
// `# lython: disable=E-type-arity`. The text is the comment as the lexer keeps it (with or
// without its `#`), the docstring of the module is one too. The key is the first word after
// `lython:`, the value the rest of the line
bool Parser::pragma_line(String const& text, String& key, String& value) {
    std::size_t at = 0;
    auto        spaces = [&](std::size_t from) {
        while (from < text.size() && (text[from] == ' ' || text[from] == '\t')) {
            from += 1;
        }
        return from;
    };

    at = spaces(0);
    // the marker: `# lython:`. The comment as the lexer keeps it has its `#` taken off and the
    // spaces after it kept (`Comment::comment` is the text of the token, which starts after the
    // `#`), so the marker is looked for at both places
    if (text.compare(at, 7, "lython:") != 0) {
        std::size_t const hash = text.find('#', at);
        if (hash == String::npos || text.compare(spaces(hash + 1), 7, "lython:") != 0) {
            return false;
        }
        at = spaces(hash + 1);
    }
    at = spaces(at + 7);
    // the key: the word up to the `=`, the value the rest of the line. The spaces of both ends
    // are dropped (the text of a comment keeps the spaces after its `#`)
    std::size_t const equal = text.find('=', at);
    if (equal == String::npos) {
        return false;
    }
    key = text.substr(at, equal - at);
    String const raw_value = text.substr(equal + 1);

    std::size_t key_end = key.size();
    while (key_end > 0 && (key[key_end - 1] == ' ' || key[key_end - 1] == '\t')) {
        key_end -= 1;
    }
    key = key.substr(0, key_end);
    // the spaces of the value are dropped one by one: `String::find_last_not_of` of a string of
    // this project drops one character only, not the set of them
    std::size_t value_begin = 0;
    while (value_begin < raw_value.size() && (raw_value[value_begin] == ' ' ||
                                              raw_value[value_begin] == '\t')) {
        value_begin += 1;
    }
    std::size_t value_end = raw_value.size();
    while (value_end > value_begin &&
           (raw_value[value_end - 1] == ' ' || raw_value[value_end - 1] == '\t' ||
            raw_value[value_end - 1] == '\r')) {
        value_end -= 1;
    }
    value = raw_value.substr(value_begin, value_end - value_begin);
    return !key.empty();
}

bool Parser::pragma_mode(String const& text, ::lython::Mode& mode) {
    // the lines of a text: the comment lines of a module, the docstring of one (a line of it)
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t const end  = text.find('\n', at);
        String       line      = end == String::npos ? text.substr(at) : text.substr(at, end - at);
        String       key, value;
        if (pragma_line(line, key, value) && key == "mode") {
            return mode_by_name(value, mode);
        }
        if (end == String::npos) {
            break;
        }
        at = end + 1;
    }
    return false;
}

// The comment lines at the beginning of the module: the comments the parser held for the
// statements of its body (the ones before the first statement, the docstring included) and the
// ones it holds for the statements that follow the body. The docstring itself is not one of them
// (it is a statement of its own, Module::docstring)
String Parser::leading_comments() {
    String text;
    auto   add = [&](Comment* comment) {
        if (comment == nullptr) {
            return;
        }
        String const line(comment->comment.data(), comment->comment.size());
        if (!text.empty()) {
            text += String("\n");
        }
        text += line;
    };

    // a comment of the parser is a statement whose value is the Comment node of it
    // (Parser::parse_comment_stmt); the comment of the statement itself is the inline one
    auto add_statement = [&](StmtNode* stmt) {
        if (stmt == nullptr) {
            return;
        }
        Expr* expr = stmt->kind == NodeKind::Expr ? cast<Expr>(stmt) : nullptr;
        if (expr != nullptr && expr->value != nullptr) {
            if (Comment* comment = cast<Comment>(expr->value)) {
                add(comment);
            }
        }
    };

    for (StmtNode* stmt: _pending_comments) {
        add_statement(stmt);
    }
    // the leading comments of the file: the head of the body of the module, the ones read before
    // the parse of it (parse_body moves them into the body)
    // the head of the body of the module, up to the first statement that is not a comment: a
    // pragma after the first statement of the module is not the pragma of the file
    bool seen_statement = false;
    for (StmtNode* stmt: module_leading_comments) {
        if (seen_statement) {
            break;
        }
        Expr* expr = stmt->kind == NodeKind::Expr ? cast<Expr>(stmt) : nullptr;
        if (expr != nullptr && expr->value != nullptr && cast<Comment>(expr->value) != nullptr) {
            add_statement(stmt);
            continue;
        }
        seen_statement = true;
    }
    return text;
}

// The pragma of the module: the comments of its body and the ones the parser held for the
// statements that follow. parse_module read the leading ones before the parse, this reads them
// again after it so that a pragma after the docstring is found too
void Parser::read_pragma(Module* /*module*/) {
    String const text = leading_comments();
    // the mode of the module: the pragma of the comments, then the one of the docstring. A mode
    // the command line named is not overridden (docs/mode.rst, the order of the dial)
    if (!options.mode_from_command_line) {
        ::lython::Mode mode;
        if (Parser::pragma_mode(text, mode)) {
            options.mode = mode;
        }
    }
    // the features and the code overrides of the pragma: the lines of the text, one pragma each
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t const end  = text.find('\n', at);
        String       line      = end == String::npos ? text.substr(at) : text.substr(at, end - at);
        String       key, value;
        if (pragma_line(line, key, value)) {
            if (key == "features") {
                for (String const& name: split(',', value)) {
                    options.features.enable(name);
                }
            } else if (key == "disable") {
                for (String const& code: split(',', value)) {
                    if (!in_list(options.disabled_codes, code)) {
                        options.disabled_codes.push_back(code);
                    }
                }
            } else if (key == "enable") {
                for (String const& code: split(',', value)) {
                    if (!in_list(options.enabled_codes, code)) {
                        options.enabled_codes.push_back(code);
                    }
                }
            }
        }
        if (end == String::npos) {
            break;
        }
        at = end + 1;
    }
}

Array<Diagnostic> Parser::diagnostics() {
    Array<Diagnostic> diagnostics;
    diagnostics.reserve(errors.size());
    for (ParsingError const& error: errors) {
        diagnostics.push_back(diagnostic(error));
    }
    return diagnostics;
}

Array<Diagnostic> Parser::filtered_diagnostics() { return filter_diagnostics(diagnostics(), options); }

Diagnostic Parser::diagnostic(ParsingError const& error) {
    return ParsingErrorPrinter::diagnostic_of(error, _lex.file_name());
}

void Parser::show_diagnostics(std::ostream& out) {
    //
    if (has_errors()) {
        out << "Parsing error messages (" << errors.size() << ")\n";

        ParsingErrorPrinter printer(out, &_lex);
        printer.with_compiler_code_loc = true;
        printer.indent                 = 1;

        for (ParsingError const& error: errors) {
            out << "  ";
            printer.print(error);
            out << "\n";
        }
    }
}

void Parser::expect_token(int expected, bool eat, Node* wip_expression, CodeLocation const& loc) {
    // the common case allocates nothing
    if (token().type() == expected) {
        if (eat) {
            next_token();
        }
        return;
    }
    return expect_tokens(Array<int>{expected}, eat, wip_expression, loc);
}

void Parser::expect_block(String const&       what,
                          int                 line,
                          Node*               wip_expression,
                          CodeLocation const& loc) {
    // comment lines do not change the indentation, the lexer emits them before the indent:
    // they are attached to the first statement of the block
    while (true) {
        if (token().type() == tok_newline) {
            next_token();
        } else if (token().type() == tok_comment) {
            _pending_comments.push_back(parse_comment_stmt(wip_expression, 0));
        } else if (token().type() == tok_incorrect && !token().identifier().empty() &&
                   lexer_error_kind(token().identifier()) == "SyntaxError") {
            // invalid comment (invalid utf-8)
            ParsingError& error = parser_kwerror(loc, "SyntaxError", token().identifier());
            add_wip_expr(error, wip_expression);
            error_recovery(&error);
        } else {
            break;
        }
    }

    if (token().type() == tok_indent) {
        _block_indent = token().col();
        next_token();
        return;
    }

    // the indentation of the block is wrong (TabError)
    if (token().type() == tok_incorrect && !token().identifier().empty()) {
        ParsingError& error =
            parser_kwerror(loc, lexer_error_kind(token().identifier()), token().identifier());
        add_wip_expr(error, wip_expression);
        next_token();
        error.received_token = token();
        PARSER_THROW(SyntaxError, error);
    }

    ParsingError& error = parser_kwerror(                                       //
        loc,                                                                    //
        "IndentationError",                                                     //
        fmtstr("expected an indented block after {} on line {}", what, line)  //
    );
    add_wip_expr(error, wip_expression);
    PARSER_THROW(SyntaxError, error);
}

OpConfig const& Parser::get_operator_config(Token const& tok) const {
    static OpConfig nothing;

    // the names, literals and punctuation are not operators (no lookup of their text)
    switch (tok.type()) {
    case tok_identifier:
    case tok_int:
    case tok_float:
    case tok_imaginary:
    case tok_string:
    case tok_docstring:
    case tok_fstring:
    case tok_formatstr:
    case tok_comment:
    case tok_incorrect: return nothing;
    default: break;
    }
    if (tok.operator_name().empty()) {
        return nothing;
    }

    Dict<String, OpConfig> const& confs = default_precedence();

    auto result = confs.find(tok.operator_name());
    if (result == confs.end()) {
        return nothing;
    }
    return result->second;
}

bool Parser::is_binary_operator_family(OpConfig const& conf) {
    return conf.binarykind != BinaryOperator::None || conf.cmpkind != CmpOperator::None ||
           conf.boolkind != BoolOperator::None;
}

void Parser::expect_operator(String const&       op,
                             bool                eat,
                             Node*               wip_expression,
                             CodeLocation const& loc) {
    Token tok = token();

    expect_token(tok_operator, eat, wip_expression, LOC);

    if (tok.operator_name() == op) {
        return;
    }

    ParsingError& error = parser_kwerror(                                         //
        loc,                                                                      //
        "SyntaxError",                                                            //
        fmtstr("Wrong operator expected {} but got {}", op, tok.operator_name())  //
                                                                                  //
    );

    add_wip_expr(error, wip_expression);
    PARSER_THROW(SyntaxError, error);
}

void Parser::expect_tokens(Array<int> const&   expected,
                           bool                eat,
                           Node*               wip_expression,
                           CodeLocation const& loc) {
    auto toktype = token().type();

    for (auto& tok: expected) {
        if (toktype == tok) {
            if (eat) {
                next_token();
            }
            return;
        }
    }
    // ----
    Array<String> expected_str;
    expected_str.reserve(expected.size());
    for (auto& ex: expected) {
        expected_str.push_back(str(TokenType(ex)));
    }

    ParsingError& error   = parser_kwerror(                            //
        loc,                                                         //
        "SyntaxError",                                               //
        fmtstr("Expected {} got {}", join(", ", expected), toktype)  //
    );
    error.expected_tokens = expected;
    error.received_token  = token();

    add_wip_expr(error, wip_expression);
    PARSER_THROW(SyntaxError, error);
}


StmtNode* Parser::parse_one(Node* parent, int depth, bool interactive) {
    TRACE_START();

    Token tok = token();
    while (in(tok.type(), tok_newline)) {
        tok = next_token();
    }

    // the parentheses of the expressions of the previous statement (their nodes can be freed)
    _parens.clear();

    if (in(token().type(), tok_desindent, tok_eof)){
        return nullptr;
    }

    // Found an unexpected token
    // eat the full line to try to recover and emit an error
    if (token().type() == tok_incorrect) {
        // the lexer explains what is wrong (invalid character, unterminated string)
        // IndentationError, TabError for the indentation of the line
        ParsingError& error = parser_kwerror(  //
            LOC,                               //
            lexer_error_kind(token().identifier()),
            token().identifier().empty() ? String("Unexpected token") : token().identifier());
        add_wip_expr(error, parent);
        if (error.error_kind != "SyntaxError") {
            // the `^` is under the first character of the statement
            next_token();
            error.received_token = token();
        }
        error_recovery(&error);

        InvalidStatement* stmt = parent->new_object<InvalidStatement>();
        stmt->tokens           = error.line;
        return stmt;
        // out.push_back(stmt);
        // continue;
    }

    // a statement indented deeper than its block: `x = 1\n  y = 1`
    if (token().type() == tok_indent) {
        ParsingError& error = parser_kwerror(LOC, "IndentationError", "unexpected indent");
        add_wip_expr(error, parent);
        while (token().type() == tok_indent) {
            _unexpected_indents += 1;
            next_token();
        }
        // the `^` is under the first character of the statement
        error.received_token = token();
        error_recovery(&error);

        InvalidStatement* stmt = parent->new_object<InvalidStatement>();
        stmt->tokens           = error.line;
        return stmt;
    }

    // Comment attach themselves to the next statement
    // when comments are inserted at the beginning of a block
    // they can be inserted to the previous block instead
    if (token().type() == tok_comment) {
        StmtNode* cmt = parse_comment_stmt(parent, depth);
        _pending_comments.push_back(cmt);
        return parse_one(parent, depth);

        // _pending_comments.push_back(cmt);
        // continue;
    }

    // we have read a bunch of comments and we are still in this block
    if (_pending_comments.size() > 0) {
        // for (auto* comment: _pending_comments) {
        //     out.push_back(comment);
        // }
        // _pending_comments.clear();

        auto element = _pending_comments.front();
        _pending_comments.erase(_pending_comments.begin());
        return element;
    }

    try {
        auto stmt = parse_statement(parent, depth + 1);

        if (interactive) {
            return stmt;
        }

        // only one liner should have the comment attached, and only the comment on its line:
        // a statement that ate its newline (`if x: pass\n# c`) leaves the comment line alone
        if (stmt->has_inline_comment() && token().type() == tok_comment && !is_empty_line) {
            stmt->comment = parse_comment(stmt, depth);
        }

        if (!is_empty_line) {
            // expects at least one newline to end the statement
            // if not we do not know what this line is supposed to be
            expect_tokens({tok_newline, tok_eof}, true, parent, LOC);
        }

        if (stmt == nullptr) {
            // return token();
            return nullptr;
        }

        // out.push_back(stmt);
        return stmt;
    } catch (RecursionDepthError const& err) {
        // a pass over the nodes being parsed (printing them) went too deep
        ParsingError* error = &parser_kwerror(LOC, "RecursionError", err.what());
        error_recovery(error);

        InvalidStatement* stmt = parent->new_object<InvalidStatement>();
        stmt->tokens           = error->line;
        return stmt;
    } catch (ParsingException const&) {
        //
        ParsingError* error = &errors[current_error];
        error_recovery(error);

        InvalidStatement* stmt = parent->new_object<InvalidStatement>();
        stmt->tokens           = error->line;
        return stmt;
        // out.push_back(stmt);
    }

    // look for the desindent token or next statement
    while (token().type() == tok_newline) {
        next_token();
    }

    // push comments here ??

    TRACE_END();
    return nullptr;
}

// The docstring is the first statement of the body when it is a string literal:
// """doc""", 'doc', r"doc", "a" "b" (not bytes, not f-strings).
// It is removed from the body, the body can be left empty
Optional<Docstring> Parser::extract_docstring(Array<StmtNode*>& body) {
    if (body.empty()) {
        return Optional<Docstring>();
    }

    Expr* stmt = cast<Expr>(body[0]);
    if (stmt == nullptr) {
        return Optional<Docstring>();
    }

    Constant* cst = cast<Constant>(stmt->value);
    if (cst == nullptr || !cst->value.is_type<String>()) {
        return Optional<Docstring>();
    }

    Docstring doc(cst->value.as<String>(), stmt->comment);
    doc.source = cst->source;
    body.erase(body.begin());
    return doc;
}

bool Parser::parse_inline_body(Node* parent, Array<StmtNode*>& out, Token& last, int depth) {
    TRACE_START();

    if (in(token().type(), tok_newline, tok_eof, tok_comment, tok_indent, tok_desindent, tok_incorrect)) {
        return false;
    }

    while (true) {
        // compound statements cannot follow the `:` on the same line: `if a: if b: pass`
        if (in(token().type(), tok_def, tok_class, tok_if, tok_for, tok_while, tok_with, tok_try,
               tok_async, tok_decorator) ||
            is_match_statement()) {
            ParsingError& error = parser_kwerror(LOC, "SyntaxError", "invalid syntax");
            add_wip_expr(error, parent);
            PARSER_THROW(SyntaxError, error);
        }

        out.push_back(parse_statement_primary(parent, depth + 1));

        if (token().type() != ';') {
            break;
        }
        next_token();

        if (is_tok_statement_ender()) {
            break;
        }
    }

    // `if x: pass  # comment` the comment belongs to the last statement
    StmtNode* stmt = out.back();
    if (stmt != nullptr && token().type() == tok_comment) {
        stmt->comment = parse_comment(stmt, depth);
    }

    last = currentline.empty() ? token() : currentline.back();
    expect_tokens({tok_newline, tok_eof}, true, parent, LOC);
    while (token().type() == tok_newline) {
        next_token();
    }
    return true;
}

Token Parser::parse_body(Node* parent, Array<StmtNode*>& out, int depth) {
    TRACE_START();
    // the column of the statements of this block (set by expect_block)
    int indent    = depth > 0 ? _block_indent : -1;
    _block_indent = -1;

    while (!in(token().type(), tok_desindent, tok_eof) || _unexpected_indents > 0) {
        // the desindent closing an unexpected indent keeps the statements in this block
        if (token().type() == tok_desindent && _unexpected_indents > 0) {
            _unexpected_indents -= 1;
            next_token();
            continue;
        }
        if (token().type() == tok_eof) {
            break;
        }

        flush_bracket_comments(parent, std::max(indent, 0), false);

        if (StmtNode* stmt = parse_one(parent, depth)) {
            // `x = (a +  # c\n b)`: the comments no bracket took are written before
            statement_bracket_comments(parent, std::max(indent, 0), out);

            // `a; b` is a list of statements in the block (like python's AST),
            // so `def f():\n    "doc"; return 1` has a docstring
            if (Inline* inlinestmt = cast<Inline>(stmt)) {
                for (StmtNode* child: inlinestmt->body) {
                    out.push_back(child);
                }
                StmtNode* last = inlinestmt->body.empty() ? nullptr : inlinestmt->body.back();
                if (last != nullptr && inlinestmt->comment != nullptr && last->comment == nullptr) {
                    last->comment = inlinestmt->comment;
                }
                continue;
            }
            out.push_back(stmt);
            continue;
        }
    }

    // an empty module (empty __init__.py) is valid, an empty block is not
    if (out.size() <= 0 && depth > 0) {
        ParsingError& error = parser_kwerror(  //
            LOC,                               //
            "SyntaxError",                     //
            "Expected a body"                  //
        );
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    auto last = token();
    flush_bracket_comments(parent, std::max(indent, 0), last.type() == tok_eof);

    // the comments read before the end of a block are pending (they attach to the next
    // statement, in the enclosing block); the ones indented like the block stay in it:
    //
    //      def f():
    //          x = 1
    //          # end of f      <- in the body of f
    //      # before g          <- before g, in the enclosing block
    //      def g(): ...
    if (last.type() == tok_desindent && depth > 0) {
        while (indent >= 0 && !_pending_comments.empty() &&
               _pending_comments.front()->col_offset >= indent) {
            out.push_back(_pending_comments.front());
            _pending_comments.erase(_pending_comments.begin());
        }
    }

    if (last.type() == tok_eof && depth == 0) {
        // reached eof, insert all the comments here
        for (auto* comment: _pending_comments) {
            out.push_back(comment);
        }
        _pending_comments.clear();
    }
    //
    expect_tokens({tok_desindent, tok_eof}, true, parent, LOC);
    return last;
}

bool Parser::is_soft_keyword(char const* name) const {
    return token().type() == tok_identifier && token().identifier() == name;
}

// The current token is the name `match`: it starts a match statement when it is followed by a
// subject and a `:` ending the line (`match x:`), otherwise it is a name
// (`match = 1`, `match.group()`, `match(x)`, `match[0]: int = 1`, `match, rest = f()`).
// python only checks the subject is an expression followed by `: NEWLINE INDENT case`,
// an expression statement can not end with a `:`, so finding it is enough
bool Parser::is_match_statement() {
    if (!is_soft_keyword("match")) {
        return false;
    }

    Array<Token> ahead;
    int          depth   = 0;   // brackets
    int          lambdas = 0;   // the `:` of a lambda is not the one of the match
    int          result  = -1;  // -1: unknown, 0: a name, 1: a match statement

    // the lexer reads an f-string as a prefix followed by a single string token,
    // the characters are read again by the parser after the lookahead
    _lex.begin_lookahead();

    while (result < 0) {
        Token const& tok = _lex.next_token();
        ahead.push_back(tok);

        if (tok.type() == tok_incorrect) {
            break;
        }

        switch (tok.type()) {
        case tok_newline:
        case tok_eof:
        case ';': result = 0; break;
        case '(':
        case '[':
        case '{': depth += 1; break;
        case ')':
        case ']':
        case '}': depth -= 1; break;
        case tok_lambda:
            if (depth == 0) {
                lambdas += 1;
            }
            break;
        case ':':
            if (depth > 0) {
                break;
            }
            if (lambdas > 0) {
                lambdas -= 1;
                break;
            }
            // `match: int` is an annotation, `match x: y` is not a match statement
            if (ahead.size() == 1) {
                result = 0;
                break;
            }
            Token const& next = _lex.next_token();
            ahead.push_back(next);
            result = in(next.type(), tok_newline, tok_comment, tok_eof) ? 1 : 0;
            break;
        }

    }

    if (result < 0) {
        // undecided: the name is followed by something that can not continue an expression
        // (`match f"{x}":`), unlike `match(...)`, `match[...]`, `match - x`
        Token const& first = ahead[0];
        result             = in(first.type(),
                    tok_identifier,
                    tok_int,
                    tok_float,
                    tok_string,
                    tok_formatstr,
                    '{',
                    tok_lambda,
                    tok_await,
                    tok_none,
                    tok_true,
                    tok_false,
                    tok_ellipsis) ? 1 : 0;
    }

    _lex.end_lookahead();
    return result == 1;
}

bool Parser::is_tok_statement_ender() const {
    // returns true if the token terminates a statement
    return in(token().type(), tok_newline, tok_eof, tok_comment);
}

bool Parser::is_tok_simple_statement_ender() const {
    return is_tok_statement_ender() || token().type() == ';';
}

void Parser::expect_simple_statement_end(Node* stmt, CodeLocation const& loc) {
    // `import math; print(1)`: the `;` is left for parse_statement,
    // the newline too: parse_statement eats it (eating it here made the comment line that
    // follows `import sys\n# comment` the inline comment of the import)
    if (token().type() == ';') {
        return;
    }
    expect_tokens({tok_newline, tok_eof}, false, stmt, loc);
}

void Parser::expect_newline(Node* stmt, CodeLocation const& loc) {
    expect_token(tok_newline, true, stmt, loc);

    while (token().type() == tok_newline) {
        next_token();
    }
}

// Statement_1
// the first yield / await / := of an expression an annotation scope evaluates (see below)
struct AnnotationScopeError {
    String    message;
    ExprNode* node = nullptr;
    bool      empty() const { return message.empty(); }
};

static AnnotationScopeError annotation_scope_error(ExprNode* expr, char const* where, ExprNode* comp = nullptr);

StmtNode* Parser::parse_function_def(Node* parent, bool async, int depth) {
    TRACE_START();

    FunctionDef* stmt  = nullptr;
    auto         start = token();
    async_mode.push_back(async);

    if (!async) {
        stmt = parent->new_object<FunctionDef>();
    } else {
        next_token();  // eat async
        stmt        = parent->new_object<AsyncFunctionDef>();
        stmt->async = true;
    }

    // popped even when a SyntaxError is thrown
    PopGuard<Array<FunctionDef*>, FunctionDef*> current_function(function_stack, stmt);

    start_code_loc(stmt, start);
    next_token();

    stmt->name = get_identifier();

    expect_token(tok_identifier, true, stmt, LOC);
    // def f[T](x: T) -> T (PEP 695)
    if (token().type() == tok_square) {
        parse_type_params(stmt, stmt->type_params, depth);
    }
    expect_token(tok_parens, true, stmt, LOC);
    stmt->args = parse_arguments(stmt, ')', depth + 1);

    if (token().type() == tok_arrow) {
        next_token();
        stmt->returns = parse_expression(stmt, depth + 1);
    }

    // def f[T](x: T) -> T: the annotations are evaluated by the annotation scope of the type
    // parameters (the defaults are not)
    if (!stmt->type_params.empty()) {
        Array<ExprNode*> annotations;
        stmt->args.visit([&](ArgumentIter<false> const& iter) {
            if (iter.arg.annotation.has_value()) {
                annotations.push_back(iter.arg.annotation.value());
            }
        });
        if (stmt->returns.has_value()) {
            annotations.push_back(stmt->returns.value());
        }
        generic_definition_error(stmt, annotations);
    }

    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("function definition", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }
    stmt->docstring = extract_docstring(stmt->body);
    end_code_loc(stmt);
    async_mode.pop_back();

    TRACE_END();
    return stmt;
}

StmtNode* Parser::parse_class_def(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<ClassDef>();
    start_code_loc(stmt, token());
    next_token();

    stmt->name = get_identifier();
    expect_token(tok_identifier, true, stmt, LOC);

    // class C[T] (PEP 695)
    if (token().type() == tok_square) {
        parse_type_params(stmt, stmt->type_params, depth);
    }

    // Parse bases
    if (token().type() == tok_parens) {
        next_token();
        parse_call_args(stmt, stmt->bases, stmt->keywords, depth + 1, &stmt->comments);
    }

    // class C[T](Base[T]): the bases and the keywords are evaluated by the annotation scope of
    // the type parameters
    if (!stmt->type_params.empty()) {
        Array<ExprNode*> exprs = stmt->bases;
        for (Keyword const& kw: stmt->keywords) {
            exprs.push_back(kw.value);
        }
        generic_definition_error(stmt, exprs);
    }

    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("class definition", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }
    stmt->docstring = extract_docstring(stmt->body);

    end_code_loc(stmt);
    return stmt;
}
ExprNode* Parser::parse_star_expression(Node* parent, int depth) {
    // star_expressions:
    //     | star_expression (',' star_expression )+ [',']
    //     | star_expression ','
    //     | star_expression
    // star_expression:
    //     | '*' bitwise_or
    //     | expression
    return parse_expression(parent, depth);
}

// target := NAME | operand.attr | operand[index] | '*' target | '(' targets ')' | '[' targets ']'
ExprNode* Parser::parse_target(Node* parent, int depth) {
    auto start_tok = token();

    // *rest
    if (is_star(token())) {
        auto star = parent->new_object<Starred>();
        start_code_loc(star, start_tok);
        next_token();
        star->value = parse_target(star, depth + 1);
        star->ctx   = ExprContext::Store;
        end_code_loc(star);
        return star;
    }

    // (a, b) or [a, b]
    if (token().type() == tok_parens || token().type() == tok_square) {
        int  close   = token().type() == tok_parens ? ')' : ']';
        bool is_list = close == ']';
        next_token();

        Array<ExprNode*> elts;
        bool             comma = false;

        while (token().type() != close) {
            elts.push_back(parse_target(parent, depth + 1));

            if (token().type() == tok_comma) {
                comma = true;
                next_token();
            } else {
                break;
            }
        }
        expect_token(close, true, parent, LOC);

        // (a) is just a group
        if (!is_list && !comma && elts.size() == 1) {
            set_parenthesized(elts[0], start_tok);
            elts[0]->parenthesized = true;  // `(yield)`, `(a if b else c)`, `(*a)`: an atom
            return elts[0];
        }

        ExprNode* seq = nullptr;
        if (is_list) {
            auto list  = parent->new_object<ListExpr>();
            list->elts = elts;
            list->ctx  = ExprContext::Store;
            seq        = list;
        } else {
            auto tuple  = parent->new_object<TupleExpr>();
            tuple->elts = elts;
            tuple->ctx  = ExprContext::Store;
            seq         = tuple;
        }
        start_code_loc(seq, start_tok);
        end_code_loc(seq);
        return seq;
    }

    // a, a.b, a[i]
    auto target = parse_operand(parent, depth + 1);
    set_context(target, ExprContext::Store);
    return target;
}

ExprNode* Parser::parse_star_targets(Node* parent, int depth) {
    auto start_tok = token();

    Array<ExprNode*> elts;
    elts.push_back(parse_target(parent, depth + 1));

    while (token().type() == tok_comma) {
        next_token();

        // trailing comma: for a, in b
        if (token().type() == tok_in || token().type() == tok_assign) {
            break;
        }
        elts.push_back(parse_target(parent, depth + 1));
    }

    if (elts.size() == 1) {
        return elts[0];
    }

    auto expr = parent->new_object<TupleExpr>();
    start_code_loc(expr, start_tok);
    expr->elts = elts;
    expr->ctx  = ExprContext::Store;
    end_code_loc(expr);
    return expr;

    // star_targets:
    //     | star_target !','
    //     | star_target (',' star_target )* [',']
    // star_target:
    //     | '*' (!'*' star_target)
    //     | target_with_star_atom
    // target_with_star_atom:
    //     | t_primary '.' NAME !t_lookahead
    //     | t_primary '[' slices ']' !t_lookahead
    //     | star_atom
    // star_atom:
    //     | NAME
    //     | '(' target_with_star_atom ')'
    //     | '(' [star_targets_tuple_seq] ')'
    //     | '[' [star_targets_list_seq] ']'
    // t_primary:
    //     | t_primary '.' NAME &t_lookahead
    //     | t_primary '[' slices ']' &t_lookahead
    //     | t_primary genexp &t_lookahead
    //     | t_primary '(' [arguments] ')' &t_lookahead
    //     | atom &t_lookahead
    // t_lookahead: '(' | '[' | '.'
}

void Parser::expect_comment_or_newline(StmtNode* stmt, int depth, CodeLocation const& loc) {
    add_inline_comment(stmt, depth);
    expect_newline(stmt, loc);
}

StmtNode* Parser::parse_for(Node* parent, int depth, bool is_async) {
    TRACE_START();

    For* stmt = nullptr;
    if (!is_async) {
        stmt = parent->new_object<For>();
    } else {
        stmt        = parent->new_object<AsyncFor>();
        stmt->async = true;
    }

    // async for / async with start at `async` (already consumed)
    start_code_loc(stmt, is_async ? _last_token : token());
    next_token();

    // Store context i.e the variables are created there
    _context.push_back(ExprContext::Store);
    stmt->target = parse_star_targets(stmt, depth + 1);
    _context.pop_back();

    // the right context was already picked up
    // set_context(stmt->target, ExprContext::Store);

    expect_token(tok_in, true, stmt, LOC);
    // for x in a, b: iterates over a tuple
    stmt->iter = parse_expression(stmt, depth + 1, true);

    expect_token(':', true, parent, LOC);

    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("'for' statement", stmt->lineno, parent, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }

    if (token().type() == tok_else) {
        int else_line = token().line();
        next_token();
        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->orelse, last, depth)) {
            MAYBE_COMMENT(stmt, else_comment);
            expect_newline(stmt, LOC);
            expect_block("'else' statement", else_line, stmt, LOC);
            last = parse_body(stmt, stmt->orelse, depth + 1);
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_while(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<While>();
    start_code_loc(stmt, token());
    next_token();

    stmt->test = parse_expression(stmt, depth + 1);
    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("'while' statement", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }

    if (token().type() == tok_else) {
        int else_line = token().line();
        next_token();
        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->orelse, last, depth)) {
            MAYBE_COMMENT(stmt, else_comment);
            expect_newline(stmt, LOC);
            expect_block("'else' statement", else_line, stmt, LOC);
            last = parse_body(stmt, stmt->orelse, depth + 1);
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_if_alt(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<If>();
    start_code_loc(stmt, token());
    next_token();
    Token last = dummy();

    // Parse first If
    {
        stmt->test = parse_expression(stmt, depth + 1);

        expect_token(':', true, stmt, LOC);
        if (!parse_inline_body(stmt, stmt->body, last, depth)) {
            expect_comment_or_newline(stmt, depth, LOC);
            expect_block("'if' statement", stmt->lineno, stmt, LOC);
            last = parse_body(stmt, stmt->body, depth + 1);
        }
    }

    while (token().type() == tok_elif) {
        int elif_line = token().line();
        next_token();

        auto test = parse_expression(stmt, depth + 1);
        expect_token(':', true, stmt, LOC);

        // We need to push a comment even if there is nothing
        // because we will zip between tests and tests_comments
        int n = int(stmt->tests_comment.size());
        stmt->tests_comment.push_back(nullptr);

        Array<StmtNode*> body;
        if (!parse_inline_body(stmt, body, last, depth)) {
            MAYBE_COMMENT(stmt, tests_comment[n]);
            expect_newline(stmt, LOC);
            expect_block("'elif' statement", elif_line, stmt, LOC);
            last = parse_body(stmt, body, depth + 1);
        }

        stmt->tests.push_back(test);
        stmt->bodies.push_back(body);
    }

    // The else belongs to the last ifexpr if any
    if (token().type() == tok_else) {
        int else_line = token().line();
        next_token();

        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->orelse, last, depth)) {
            MAYBE_COMMENT(stmt, else_comment);
            expect_newline(stmt, LOC);
            expect_block("'else' statement", else_line, stmt, LOC);
            last = parse_body(stmt, stmt->orelse, depth + 1);
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_if(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<If>();
    start_code_loc(stmt, token());
    next_token();

    stmt->test = parse_expression(stmt, depth + 1);

    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("'if' statement", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }

    // The else belongs to the last if if any
    if (token().type() == tok_else) {
        int else_line = token().line();
        next_token();

        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->orelse, last, depth)) {
            MAYBE_COMMENT(stmt, else_comment);
            expect_newline(stmt, LOC);
            expect_block("'else' statement", else_line, stmt, LOC);
            last = parse_body(stmt, stmt->orelse, depth + 1);
        }
    }

    // This is interesting looks like python does not chain ifs in the AST
    if (token().type() == tok_elif) {
        auto elseif = parse_if(stmt, depth + 1);
        stmt->orelse.push_back(elseif);
    }

    end_code_loc(stmt);
    return stmt;
}

// Pattern grammar (PEP 634)
// --------------------------
//
//  case_block     := "case" patterns [guard] ':' block
//  patterns       := open_sequence | pattern
//  pattern        := or_pattern ['as' NAME]
//  or_pattern     := closed ('|' closed)*
//  closed         := literal | capture | wildcard | value | group
//                  | sequence | mapping | class
//  open_sequence  := maybe_star (',' maybe_star)* [',']
//  maybe_star     := '*' NAME | pattern
//

static bool is_operator(Token const& tok, const char* op) {
    return (tok.type() == tok_operator || tok.type() == tok_star || tok.type() == tok_binaryop ||
            tok.type() == tok.operator_name()[0]) &&
           tok.operator_name() == op;
}

// pattern separator list, used by sequence and parenthesized patterns
// stops at `close` (not consumed)
static void parse_pattern_list(Parser* self, MatchSequence* pat, int close, int depth) {
    while (self->token().type() != close) {
        pat->patterns.push_back(self->parse_maybe_star_pattern(pat, depth + 1));

        if (self->token().type() == tok_comma) {
            self->next_token();
        } else {
            break;
        }
    }
}

// [<pattern>, <pattern>, ...]
Pattern* Parser::parse_match_sequence(Node* parent, int depth) {
    TRACE_START();

    auto pat = parent->new_object<MatchSequence>();
    start_code_loc(pat, token());
    next_token();

    parse_pattern_list(this, pat, ']', depth);

    end_code_loc(pat, token());
    expect_token(']', true, pat, LOC);
    TRACE_END();
    return pat;
}

// ()  | (<pattern>) | (<pattern>,) | (<pattern>, <pattern>, ...)
Pattern* Parser::parse_match_group_or_sequence(Node* parent, int depth) {
    TRACE_START();

    Token start = token();
    next_token();

    // () empty sequence
    if (token().type() == ')') {
        auto pat  = parent->new_object<MatchSequence>();
        pat->open = '(';
        start_code_loc(pat, start);
        end_code_loc(pat, token());
        next_token();
        return pat;
    }

    Pattern* first = parse_maybe_star_pattern(parent, depth + 1);

    // (<pattern>) is just a group
    if (token().type() == ')' && first->kind != NodeKind::MatchStar) {
        next_token();
        set_parenthesized(first, start);
        return first;
    }

    auto pat  = parent->new_object<MatchSequence>();
    pat->open = '(';
    start_code_loc(pat, start);
    pat->patterns.push_back(first);

    if (token().type() == tok_comma) {
        next_token();
        parse_pattern_list(this, pat, ')', depth);
    }

    end_code_loc(pat, token());
    expect_token(')', true, pat, LOC);
    return pat;
}

// *<identifier>
Pattern* Parser::parse_match_star(Node* parent, int depth) {
    TRACE_START();

    auto pat = parent->new_object<MatchStar>();
    start_code_loc(pat, token());
    next_token();

    // *_ is a wildcard and does not bind anything
    String name = get_identifier();
    if (name != "_") {
        pat->name = Identifier(name);
    }
    expect_token(tok_identifier, true, pat, LOC);

    end_code_loc(pat);
    return pat;
}

Pattern* Parser::parse_maybe_star_pattern(Node* parent, int depth) {
    if (is_operator(token(), "*")) {
        return parse_match_star(parent, depth);
    }
    return parse_pattern(parent, depth);
}

// <name_or_attr>(<pattern>..., <identifier>=<pattern>)
Pattern* Parser::parse_match_class(Node* parent, ExprNode* cls, int depth) {
    TRACE_START();

    auto pat = parent->new_object<MatchClass>();
    start_from(pat, cls);
    pat->cls = cls;

    expect_token(tok_parens, true, pat, LOC);

    bool keyword = false;
    while (token().type() != ')') {
        // keyword arguments are starting
        if (token().type() == tok_identifier && peek_token().type() == tok_assign) {
            keyword = true;
        }

        if (!keyword) {
            pat->patterns.push_back(parse_pattern(pat, depth + 1));
        } else {
            pat->kwd_attrs.push_back(get_identifier());
            expect_token(tok_identifier, true, pat, LOC);
            expect_token(tok_assign, true, pat, LOC);
            pat->kwd_patterns.push_back(parse_pattern(pat, depth + 1));
        }

        if (token().type() == tok_comma) {
            next_token();
        } else {
            break;
        }
    }

    end_code_loc(pat, token());
    expect_token(')', true, pat, LOC);
    return pat;
}

// `1`, `"a"`, `-1`, `None`: keys whose value is known when parsing
static bool is_literal_key(ExprNode* key) {
    if (UnaryOp* unary = cast<UnaryOp>(key)) {
        key = unary->operand;
    }
    return key != nullptr && key->kind == NodeKind::Constant;
}

// A literal mapping key as python sees it:
//  `identity` is equal for keys python considers equal (1, 1.0, True and 0x1 are the same key)
//  `repr` is the python repr used in the error messages ('a', b'x', 16, 1.0)
struct LiteralKey {
    String identity;
    String repr;
};

static LiteralKey literal_key(ExprNode* key) {
    bool negative = false;
    if (UnaryOp* unary = cast<UnaryOp>(key)) {
        negative = unary->op == UnaryOperator::USub;
        key      = unary->operand;
    }

    Value const& value = cast<Constant>(key)->value;
    String       sign  = negative ? "-" : "";

    auto integer = [&](String digits) -> LiteralKey {
        String text = (digits == "0" ? "" : sign) + digits;
        return {"n" + text, text};
    };

    auto stream = [](Value const& v) {
        StringStream ss;
        ss << v;
        return ss.str();
    };

    if (value.is_type<String>()) {
        String const& text  = value.as<String>();
        bool          dq    = text.find('"') != String::npos;
        bool          sq    = text.find('\'') != String::npos;
        char          quote = (sq && !dq) ? '"' : '\'';
        return {"s" + text, String(1, quote) + escape_string(text, quote) + String(1, quote)};
    }
    if (value.is_type<Bytes>()) {
        String const& data = value.as<Bytes>().data;
        return {"b" + data, bytes_repr(data)};
    }
    if (value.is_type<bool>()) {
        LiteralKey k = integer(value.as<bool>() ? "1" : "0");
        k.repr       = value.as<bool>() ? "True" : "False";
        return k;
    }
    if (value.is_type<float64>()) {
        float64 f = value.as<float64>();
        f         = negative ? -f : f;
        String repr = float_repr(f);
        // 1.0 is the key 1
        if (std::isfinite(f) && std::trunc(f) == f && std::abs(f) < 9.0e18) {
            return {"n" + String(std::to_string(int64(f)).c_str()), repr};
        }
        return {"f" + repr, repr};
    }
    if (value.is_type<Imaginary>()) {
        float64 imag = value.as<Imaginary>().imag;
        String  repr = sign + stream(value);
        if (imag == 0) {
            return {"n0", repr};
        }
        return {"j" + String(negative ? "-" : "") + float_repr(imag), repr};
    }
    if (value.is_type<_None>()) {
        return {"None", "None"};
    }
    if (value.is_type<_Ellipsis>()) {
        return {"...", "Ellipsis"};
    }
    // int32, int64, uint64, BigInt
    return integer(stream(value));
}

// { <literal|value>: <pattern>, ..., **<identifier> }
Pattern* Parser::parse_match_mapping(Node* parent, int depth) {
    TRACE_START();

    auto pat = parent->new_object<MatchMapping>();
    start_code_loc(pat, token());
    next_token();

    while (token().type() != '}') {

        if (is_operator(token(), "**")) {
            next_token();
            pat->rest = Identifier(get_identifier());
            expect_token(tok_identifier, true, pat, LOC);

            // allow trailing comma
            if (token().type() == tok_comma) {
                next_token();
            }
            break;
        }

        auto key = parse_expression(pat, depth + 1);

        // literal keys must be unique (keys read from a value are checked when matching)
        if (is_literal_key(key)) {
            LiteralKey literal = literal_key(key);
            for (ExprNode* other: pat->keys) {
                if (is_literal_key(other) && literal_key(other).identity == literal.identity) {
                    parser_kwerror(LOC,
                                   "SyntaxError",
                                   "mapping pattern checks duplicate key (" + literal.repr + ")");
                    break;
                }
            }
        }

        expect_token(':', true, pat, LOC);
        auto child = parse_pattern(pat, depth + 1);

        pat->keys.push_back(key);
        pat->patterns.push_back(child);

        if (token().type() == tok_comma) {
            next_token();
        } else {
            break;
        }
    }

    end_code_loc(pat, token());
    expect_token('}', true, pat, LOC);
    return pat;
}

// <closed> | <closed> | ...
Pattern* Parser::parse_match_or(Node* parent, Pattern* child, int depth) {
    TRACE_START();

    auto pat = parent->new_object<MatchOr>();
    pat->patterns.push_back(child);

    start_from(pat, child);

    while (is_operator(token(), "|")) {
        next_token();
        pat->patterns.push_back(parse_pattern_1(pat, depth + 1));
    }

    end_code_loc(pat);
    return pat;
}

// <pattern> as <identifier>
Pattern* Parser::parse_match_as(Node* parent, Pattern* primary, int depth) {
    auto pat     = parent->new_object<MatchAs>();
    pat->pattern = primary;

    start_from(pat, primary);
    expect_token(tok_as, true, pat, LOC);
    pat->name = Identifier(get_identifier());

    end_code_loc(pat, token());
    expect_token(tok_identifier, true, pat, LOC);
    return pat;
}

// <identifier>          => capture
// _                     => wildcard
// <name>.<attr>...      => value
// <name>.<attr>...(...) => class
Pattern* Parser::parse_match_as_or_class(Node* parent, int depth) {
    TRACE_START();

    Token  start = token();
    String name  = get_identifier();

    bool dotted = peek_token().type() == tok_dot;
    bool call   = peek_token().type() == tok_parens;

    // capture or wildcard
    if (!dotted && !call) {
        auto pat = parent->new_object<MatchAs>();
        start_code_loc(pat, start);
        if (name != "_") {
            pat->name = Identifier(name);
        }
        end_code_loc(pat, token());
        next_token();
        return pat;
    }

    // value or class: name_or_attr
    Name* nm = parent->new_object<Name>();
    start_code_loc(nm, start);
    nm->id  = Identifier(name);
    nm->ctx = ExprContext::Load;
    end_code_loc(nm, token());
    next_token();

    ExprNode* value = nm;
    while (token().type() == tok_dot) {
        next_token();

        auto attr   = parent->new_object<Attribute>();
        attr->value = value;
        attr->ctx   = ExprContext::Load;
        attr->attr  = Identifier(get_identifier());
        start_code_loc(attr, start);
        end_code_loc(attr, token());
        expect_token(tok_identifier, true, attr, LOC);
        value = attr;
    }

    if (token().type() == tok_parens) {
        return parse_match_class(parent, value, depth);
    }

    auto pat   = parent->new_object<MatchValue>();
    pat->value = value;
    start_from(pat, value);
    end_from(pat, value);
    return pat;
}

// Kept for API compatibility
Pattern* Parser::parse_match_as(Node* parent, int depth) {
    return parse_match_as_or_class(parent, depth);
}

Pattern* Parser::parse_match_class(Node* parent, int depth) {
    return parse_match_as_or_class(parent, depth);
}

// closed pattern
Pattern* Parser::parse_pattern_1(Node* parent, int depth) {
    TRACE_START();

    switch (token().type()) {
    case tok_square: return parse_match_sequence(parent, depth);
    case tok_parens: return parse_match_group_or_sequence(parent, depth);
    case tok_curly: return parse_match_mapping(parent, depth);
    case tok_identifier: return parse_match_as_or_class(parent, depth);

    // None, True, False are compared by identity
    case tok_none:
    case tok_true:
    case tok_false: {
        auto pat   = parent->new_object<MatchSingleton>();
        start_code_loc(pat, token());
        pat->value = get_value(pat);
        end_code_loc(pat, token());
        next_token();
        return pat;
    }

    // Literals are compared by equality
    case tok_int:
    case tok_float: {
        auto pat   = parent->new_object<MatchValue>();
        start_code_loc(pat, token());
        pat->value = parse_constant(pat, depth + 1);
        end_code_loc(pat);
        return pat;
    }

    // "a", b"a", "a" "b"
    case tok_string:
    case tok_docstring:
    case tok_formatstr: {
        auto pat = parent->new_object<MatchValue>();
        start_code_loc(pat, token());
        pat->value = parse_strings(pat, depth + 1);
        if (pat->value->kind == NodeKind::JoinedStr) {
            ParsingError& error = parser_kwerror(
                LOC, "SyntaxError", "patterns may only match literals and attribute lookups");
            add_wip_expr(error, parent);
            PARSER_THROW(SyntaxError, error);
        }
        end_code_loc(pat);
        return pat;
    }

    default: break;
    }

    // Negative number: -1, -1.5
    if (is_operator(token(), "-")) {
        auto pat = parent->new_object<MatchValue>();
        start_code_loc(pat, token());

        auto neg = pat->new_object<UnaryOp>();
        neg->op  = UnaryOperator::USub;
        start_code_loc(neg, token());
        next_token();

        if (token().type() != tok_int && token().type() != tok_float) {
            ParsingError& error = parser_kwerror(LOC, "SyntaxError", "Expected a number after `-`");
            add_wip_expr(error, parent);
            PARSER_THROW(SyntaxError, error);
        }

        neg->operand = parse_constant(neg, depth + 1);
        pat->value   = neg;
        end_code_loc(neg);
        end_code_loc(pat);
        return pat;
    }

    ParsingError& error = parser_kwerror(LOC, "SyntaxError", "Invalid pattern");
    add_wip_expr(error, parent);
    PARSER_THROW(SyntaxError, error);
    return nullptr;
}

// or_pattern ['as' NAME]
Pattern* Parser::parse_pattern(Node* parent, int depth) {
    TRACE_START();

    Pattern* pat = parse_pattern_1(parent, depth);

    if (is_operator(token(), "|")) {
        pat = parse_match_or(parent, pat, depth);
    }

    if (token().type() == tok_as) {
        pat = parse_match_as(parent, pat, depth);
    }

    // could be ":" or "if"
    return pat;
}

// open_sequence | pattern
Pattern* Parser::parse_case_patterns(Node* parent, int depth) {
    Token    start = token();
    Pattern* first = parse_maybe_star_pattern(parent, depth);

    if (token().type() != tok_comma) {
        return first;
    }

    // case a, *b:
    auto seq  = parent->new_object<MatchSequence>();
    seq->open = '\0';
    start_code_loc(seq, start);
    seq->patterns.push_back(first);

    while (token().type() == tok_comma) {
        next_token();

        // trailing comma
        if (token().type() == ':' || token().type() == tok_if) {
            break;
        }
        seq->patterns.push_back(parse_maybe_star_pattern(seq, depth + 1));
    }

    end_code_loc(seq);
    return seq;
}

Token Parser::parse_match_case(Node* parent, Array<MatchCase>& out, int depth) {
    TRACE_START();

    Token last = token();

    while (token().type() != tok_desindent) {
        MatchCase case_;
        int case_line = token().line();
        // python gives no location to a case: the span of the clause is kept for the line
        // information of the compiler
        Token case_tok = token();
        // `case` is a soft keyword (a name elsewhere)
        if (is_soft_keyword("case")) {
            next_token();
        } else {
            expect_token(tok_case, true, parent, LOC);
        }
        start_code_loc(&case_, case_tok);
        // Patern
        case_.pattern = parse_case_patterns(parent, depth);

        // Guard
        if (token().type() == tok_if) {
            next_token();
            case_.guard = parse_expression(parent, depth + 1);
        }

        expect_token(':', true, parent, LOC);
        // Branch
        if (!parse_inline_body(parent, case_.body, last, depth)) {
            MAYBE_COMMENT(&case_, comment);
            expect_newline(parent, LOC);
            expect_block("'case' statement", case_line, parent, LOC);
            last = parse_body(parent, case_.body, depth + 1);
        }
        // the case ends with its body: the `:` of an inline body (`case _: pass`) is not the
        // last token, the newline of an inline body and the desindent ending the block are not
        // part of it either
        if (last.type() == tok_newline || last.type() == tok_desindent) {
            end_code_loc(&case_);
        } else {
            end_code_loc(&case_, last);
        }
        out.push_back(case_);

        // Stop if next token is not for another branch
        if (!is_soft_keyword("case")) {
            expect_tokens({tok_desindent, tok_eof}, false, parent, LOC);
            break;
        }
    }

    return last;
}

StmtNode* Parser::parse_match(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Match>();
    start_code_loc(stmt, token());
    next_token();

    stmt->subject = parse_expression(stmt, depth + 1);
    // `match a, *b:` the subject is a tuple
    if (token().type() == tok_comma) {
        next_token();
        stmt->subject = parse_literal<TupleExpr>(this, stmt, stmt->subject, 0, depth + 1);
    }
    expect_token(':', true, stmt, LOC);
    expect_comment_or_newline(stmt, depth, LOC);
    expect_block("'match' statement", stmt->lineno, parent, LOC);

    auto last = parse_match_case(stmt, stmt->cases, depth);

    expect_tokens({tok_desindent, tok_eof}, true, stmt, LOC);
    end_code_loc(stmt);
    TRACE_END();
    return stmt;
}

void Parser::parse_withitem(Node* parent, Array<WithItem>& out, int depth) {
    TRACE_START();

    while (token().type() != ':') {
        // python gives no location to a with item: the span of `a as b` is kept for the
        // line information of the compiler
        Token start = token();
        WithItem item;
        start_code_loc(&item, start);

        item.context_expr = parse_expression(parent, depth + 1);

        if (token().type() == tok_as) {
            next_token();
            // any expression: sema reports the invalid targets (`as f()`: cannot assign to
            // function call)
            item.optional_vars = parse_expression(parent, depth + 1);
            set_context(item.optional_vars.value(), ExprContext::Store);
        }

        end_code_loc(&item);

        out.push_back(item);

        if (token().type() == tok_comma) {
            next_token();
        } else {
            break;
        }
    }
}

StmtNode* Parser::parse_with(Node* parent, int depth, bool is_async) {
    TRACE_START();

    With* stmt = nullptr;
    if (!is_async) {
        stmt = parent->new_object<With>();
    } else {
        stmt        = parent->new_object<AsyncWith>();
        stmt->async = true;
    }

    // async for / async with start at `async` (already consumed)
    start_code_loc(stmt, is_async ? _last_token : token());
    next_token();

    parse_withitem(stmt, stmt->items, depth + 1);

    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("'with' statement", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }
    end_code_loc(stmt);

    return stmt;
}

StmtNode* Parser::parse_raise(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Raise>();
    start_code_loc(stmt, token());
    next_token();

    if (!is_tok_simple_statement_ender()) {
        stmt->exc = parse_expression(stmt, depth + 1);

        if (token().type() == tok_from) {
            next_token();
            stmt->cause = parse_expression(stmt, depth + 1);
        }

        end_code_loc(stmt);
    } else {
        // the newline ending a bare `raise` / `return` is left to the caller: in an inline body
        // (`except E: raise`) it can be followed by a dedent
        end_code_loc(stmt);
    }

    return stmt;
}

Token Parser::parse_except_handler(Try* parent, Array<ExceptHandler>& out, int depth) {
    TRACE_START();

    while (token().type() == tok_except) {
        int   except_line = token().line();
        Token except_tok  = token();
        ExceptHandler handler;
        // python's handler spans the `except` clause and its body
        start_code_loc(&handler, except_tok);
        next_token();

        // except* E: (PEP 654), every handler of the try is a star handler or none is
        bool star = is_star(token());
        if (out.size() == 0) {
            parent->is_star = star;
        } else if (star != parent->is_star) {
            ParsingError& error = parser_kwerror(
                LOC, "SyntaxError", "cannot have both 'except' and 'except*' on the same 'try'");
            error.received_token = except_tok;
            add_wip_expr(error, parent);
            PARSER_THROW(SyntaxError, error);
        }
        if (star) {
            next_token();
            if (token().type() == ':') {
                ParsingError& error =
                    parser_kwerror(LOC, "SyntaxError", "expected one or more exception types");
                add_wip_expr(error, parent);
                PARSER_THROW(SyntaxError, error);
            }
        }

        if (token().type() != ':') {
            handler.type = parse_expression(parent, depth + 1);

            if (token().type() == tok_as) {
                next_token();
                handler.name = get_identifier();
                expect_token(tok_identifier, true, parent, LOC);
            }
        }

        expect_token(':', true, parent, LOC);
        Token last = dummy();
        if (!parse_inline_body(parent, handler.body, last, depth)) {
            add_inline_comment(parent, &handler, depth);
            expect_newline(parent, LOC);
            expect_block("'except' statement", except_line, parent, LOC);
            last = parse_body(parent, handler.body, depth + 1);
        }
        // the handler ends with its body: the `:` of an inline body (`except E: pass`) is not
        // the last token, the newline of an inline body and the desindent ending the block are
        // not part of it either
        if (last.type() == tok_newline || last.type() == tok_desindent) {
            end_code_loc(&handler);
        } else {
            end_code_loc(&handler, last);
        }

        out.push_back(handler);
    };

    return token();
}

StmtNode* Parser::parse_try(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Try>();
    start_code_loc(stmt, token());
    next_token();

    expect_token(':', true, stmt, LOC);
    Token last = dummy();
    if (!parse_inline_body(stmt, stmt->body, last, depth)) {
        expect_comment_or_newline(stmt, depth, LOC);
        expect_block("'try' statement", stmt->lineno, stmt, LOC);
        last = parse_body(stmt, stmt->body, depth + 1);
    }

    // try: ... finally: ... has no handlers
    if (token().type() != tok_finally) {
        expect_token(tok_except, false, stmt, LOC);
        parse_except_handler(stmt, stmt->handlers, depth + 1);
    }

    // else is only allowed after an except
    if (token().type() == tok_else && stmt->handlers.size() > 0) {
        int else_line = token().line();
        next_token();  // else
        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->orelse, last, depth)) {
            MAYBE_COMMENT(stmt, else_comment);
            expect_newline(stmt, LOC);
            expect_block("'else' statement", else_line, stmt, LOC);
            parse_body(stmt, stmt->orelse, depth + 1);
        }
    }

    if (token().type() == tok_finally) {
        int finally_line = token().line();
        next_token();  // finally
        expect_token(':', true, stmt, LOC);

        if (!parse_inline_body(stmt, stmt->finalbody, last, depth)) {
            MAYBE_COMMENT(stmt, finally_comment);
            expect_newline(stmt, LOC);
            expect_block("'finally' statement", finally_line, stmt, LOC);
            parse_body(stmt, stmt->finalbody, depth + 1);
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_assert(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Assert>();
    start_code_loc(stmt, token());
    next_token();

    //
    stmt->test = parse_expression(stmt, depth + 1);
    //

    if (token().type() == tok_comma) {
        next_token();
        stmt->msg = parse_expression(stmt, depth + 1);
    }

    end_code_loc(stmt);
    return stmt;
}

bool is_dot(Token const& tok) {
    return (tok.type() == tok_operator && tok.operator_name() == ".") || tok.type() == tok_dot;
}

String Parser::parse_module_path(Node* parent, int& level, int depth) {
    level = 0;
    Array<String> path;
    bool          last_was_dot = false;

    // import <path> as adasd
    // from <path> import cd as xyz

    while (true) {
        // relative path: `...` is lexed as an ellipsis
        if (is_dot(token()) && path.size() <= 0) {
            level += 1;
            next_token();
            continue;
        }
        if (token().type() == tok_ellipsis && path.size() <= 0) {
            level += 3;
            next_token();
            continue;
        }

        // module name
        if (token().type() == tok_identifier) {
            path.push_back(get_identifier());
            next_token();
        }

        // separator
        if (is_dot(token())) {
            next_token();

            // need an identifier after a `.`
            if (token().type() != tok_identifier) {
                ParsingError& error = parser_kwerror(  //
                    LOC,                               //
                    "SyntaxError",                     //
                    "expect name after ."              //
                );
                add_wip_expr(error, parent);
                PARSER_THROW(SyntaxError, error);
            }
        }

        // we have reached the end of the path (`a, b` and `(a, b)` in from imports)
        if (in(token().type(), tok_import, tok_as, tok_newline, tok_eof) || token().type() == ',' ||
            token().type() == ')' || token().type() == ';' || token().type() == tok_comment) {
            break;
        }

        //
        expect_tokens({tok_dot, tok_identifier}, false, parent, LOC);
    }

    return join(".", path);
}

void Parser::parse_alias(Node* parent, Array<Alias>& out, int depth, Array<int>* lines) {
    TRACE_START();

    while (!is_tok_simple_statement_ender()) {
        Alias alias;
        if (lines != nullptr) {
            lines->push_back(token().line());
        }

        // python's alias spans the dotted path and the `as name` (or just the `*`)
        start_code_loc(&alias, token());

        int level  = 0;
        alias.name = parse_module_path(parent, level, depth);

        if (token().type() == tok_as) {
            next_token();
            alias.asname = get_identifier();
            expect_token(tok_identifier, true, parent, LOC);
        }

        end_code_loc(&alias);
        out.push_back(alias);

        if (token().type() == ',') {
            next_token();
            // trailing comma inside parentheses
            if (token().type() == ')') {
                break;
            }
            if (token().type() != tok_identifier) {
                ParsingError& error = parser_kwerror(  //
                    LOC,                               //
                    "SyntaxError",                     //
                    "Expect identifier after ,"        //
                );
                add_wip_expr(error, parent);
                PARSER_THROW(SyntaxError, error);
            }
        } else {
            break;
        }
    }

    if (out.size() <= 0) {
        ParsingError& error = parser_kwerror(  //
            LOC,                               //
            "SyntaxError",                     //
            "Expect packages"                  //
        );
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }
}

StmtNode* Parser::parse_import(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Import>();
    start_code_loc(stmt, token());
    next_token();

    parse_alias(stmt, stmt->names, depth + 1);

    end_code_loc(stmt);
    add_inline_comment(stmt, depth);
    expect_simple_statement_end(stmt, LOC);
    return stmt;
}

StmtNode* Parser::parse_import_from(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<ImportFrom>();
    start_code_loc(stmt, token());
    next_token();

    int level    = 0;
    stmt->module = parse_module_path(parent, level, depth);
    if (level > 0) {
        stmt->level = level;
    }

    expect_token(tok_import, true, stmt, LOC);

    if (is_operator(token(), "*")) {
        // from module import *
        Alias alias;
        start_code_loc(&alias, token());
        alias.name = "*";
        next_token();
        end_code_loc(&alias);
        stmt->names.push_back(alias);
    } else if (token().type() == tok_parens) {
        // from module import (a, b,)
        next_token();
        int        open_line = _last_token.line();
        Array<int> starts;
        parse_alias(stmt, stmt->names, depth + 1, &starts);
        take_bracket_comments(stmt, open_line, starts, stmt->comments);
        expect_token(')', true, stmt, LOC);
    } else {
        parse_alias(stmt, stmt->names, depth + 1);
    }

    end_code_loc(stmt);
    add_inline_comment(stmt, depth);
    expect_simple_statement_end(stmt, LOC);
    return stmt;
}

StmtNode* Parser::parse_global(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Global>();
    start_code_loc(stmt, token());
    next_token();

    while (token().type() != tok_newline) {
        stmt->names.push_back(get_identifier());
        expect_token(tok_identifier, true, parent, LOC);

        if (token().type() == ',') {
            next_token();
        } else {
            break;
        }
    }

    end_code_loc(stmt);
    return stmt;
}

// type_params: '[' ','.type_param+ [','] ']'
// The value of a type alias and the bound of a type parameter are evaluated by a function of
// their own (see the lowering): like python, they cannot contain a yield, an await or a := (the
// lambdas are functions of their own, the comprehensions are scopes of their own except for
// their first iterable)

// the first forbidden expression of `expr` and the message of the error: one walk, so the node
// the error points at and the message it carries cannot drift apart. `node` is the expression the
// caret is under (the forbidden one, the `await` expression itself, the target of a `:=`), the
// message the one of the first forbidden expression found, empty when there is none
static AnnotationScopeError annotation_scope_error(ExprNode* expr, char const* where, ExprNode* comp) {
    AnnotationScopeError none;
    if (expr == nullptr) {
        return none;
    }
    auto all = [&](Array<ExprNode*> const& exprs, ExprNode* c) -> AnnotationScopeError {
        for (ExprNode* e: exprs) {
            AnnotationScopeError err = annotation_scope_error(e, where, c);
            if (!err.message.empty()) {
                return err;
            }
        }
        return none;
    };
    auto opt = [&](Optional<ExprNode*> const& e) -> AnnotationScopeError {
        return e.has_value() ? annotation_scope_error(e.value(), where, comp) : none;
    };
    // the generators of a comprehension: the first iterable is evaluated by the enclosing scope
    auto generators = [&](ExprNode* self, Array<Comprehension> const& gens) -> AnnotationScopeError {
        AnnotationScopeError none;
        for (int i = 0; i < int(gens.size()); i++) {
            if (gens[i].is_async && self->kind != NodeKind::GeneratorExp) {
                return {"asynchronous comprehension outside of an asynchronous function", self};
            }
            AnnotationScopeError err = annotation_scope_error(gens[i].iter, where, i == 0 ? comp : self);
            if (err.message.empty()) {
                err = annotation_scope_error(gens[i].target, where, self);
            }
            if (err.message.empty()) {
                err = all(gens[i].ifs, self);
            }
            if (!err.message.empty()) {
                return err;
            }
        }
        return none;
    };
    // `where` is "type alias", "TypeVar bound" or "generic" (the definition of a generic)
    bool   generic = String(where) == "generic";
    String within  = generic ? String("within the definition of a generic") : String("within a ") + where;
    auto forbidden = [&](char const* what, ExprNode* node) -> AnnotationScopeError {
        return comp == nullptr ? AnnotationScopeError{String(what) + " cannot be used " + within, node} : none;
    };
    auto inside_comp = [&]() -> String {
        switch (comp->kind) {
        case NodeKind::SetComp: return "'yield' inside set comprehension";
        case NodeKind::DictComp: return "'yield' inside dict comprehension";
        case NodeKind::GeneratorExp: return "'yield' inside generator expression";
        default: return "'yield' inside list comprehension";
        }
    };

    switch (expr->kind) {
    case NodeKind::Yield:
    case NodeKind::YieldFrom:
        return comp != nullptr ? AnnotationScopeError{inside_comp(), expr} : forbidden("yield expression", expr);
    case NodeKind::Await:
        if (comp != nullptr) {
            if (comp->kind == NodeKind::GeneratorExp) {
                return annotation_scope_error(cast<Await>(expr)->value, where, comp);
            }
            return {"asynchronous comprehension outside of an asynchronous function", expr};
        }
        // the caret is under the whole `await` expression, not under its value
        return forbidden("await expression", expr);
    case NodeKind::NamedExpr:
        if (comp != nullptr) {
            return {String("assignment expression within a comprehension cannot be used ") +
                        (generic ? within : String("in a ") + where),
                    expr};
        }
        // `(y := 1)`: the assignment expression keeps the range of the whole expression, the
        // caret is under its target
        return forbidden("named expression", cast<NamedExpr>(expr)->target != nullptr ? cast<NamedExpr>(expr)->target
                                                                                      : expr);
    case NodeKind::Lambda: {
        // the defaults are evaluated by the enclosing scope, the body is a function
        Lambda* n = cast<Lambda>(expr);
        AnnotationScopeError err = all(n->args.defaults, comp);
        return err.message.empty() ? all(n->args.kw_defaults, comp) : err;
    }
    case NodeKind::ListComp: {
        ListComp*             n   = cast<ListComp>(expr);
        AnnotationScopeError err = generators(n, n->generators);
        return err.message.empty() ? annotation_scope_error(n->elt, where, n) : err;
    }
    case NodeKind::SetComp: {
        SetComp*             n   = cast<SetComp>(expr);
        AnnotationScopeError err = generators(n, n->generators);
        return err.message.empty() ? annotation_scope_error(n->elt, where, n) : err;
    }
    case NodeKind::GeneratorExp: {
        GeneratorExp*         n   = cast<GeneratorExp>(expr);
        AnnotationScopeError err = generators(n, n->generators);
        return err.message.empty() ? annotation_scope_error(n->elt, where, n) : err;
    }
    case NodeKind::DictComp: {
        DictComp*             n   = cast<DictComp>(expr);
        AnnotationScopeError err = generators(n, n->generators);
        if (err.message.empty()) {
            err = annotation_scope_error(n->key, where, n);
        }
        return err.message.empty() ? annotation_scope_error(n->value, where, n) : err;
    }
    case NodeKind::BoolOp: return all(cast<BoolOp>(expr)->values, comp);
    case NodeKind::BinOp: {
        BinOp*                 n   = cast<BinOp>(expr);
        AnnotationScopeError err = annotation_scope_error(n->left, where, comp);
        return err.message.empty() ? annotation_scope_error(n->right, where, comp) : err;
    }
    case NodeKind::UnaryOp: return annotation_scope_error(cast<UnaryOp>(expr)->operand, where, comp);
    case NodeKind::IfExp: {
        IfExp*                 n   = cast<IfExp>(expr);
        AnnotationScopeError err = annotation_scope_error(n->test, where, comp);
        if (err.message.empty()) {
            err = annotation_scope_error(n->body, where, comp);
        }
        return err.message.empty() ? annotation_scope_error(n->orelse, where, comp) : err;
    }
    case NodeKind::DictExpr: {
        DictExpr*             n   = cast<DictExpr>(expr);
        AnnotationScopeError err = all(n->keys, comp);
        return err.message.empty() ? all(n->values, comp) : err;
    }
    case NodeKind::SetExpr: return all(cast<SetExpr>(expr)->elts, comp);
    case NodeKind::ListExpr: return all(cast<ListExpr>(expr)->elts, comp);
    case NodeKind::TupleExpr: return all(cast<TupleExpr>(expr)->elts, comp);
    case NodeKind::Compare: {
        Compare*              n   = cast<Compare>(expr);
        AnnotationScopeError err = annotation_scope_error(n->left, where, comp);
        return err.message.empty() ? all(n->comparators, comp) : err;
    }
    case NodeKind::Call: {
        Call*                 n   = cast<Call>(expr);
        AnnotationScopeError err = annotation_scope_error(n->func, where, comp);
        if (err.message.empty()) {
            err = all(n->args, comp);
        }
        if (err.message.empty()) {
            err = all(n->varargs, comp);
        }
        for (int i = 0; err.message.empty() && i < int(n->keywords.size()); i++) {
            err = annotation_scope_error(n->keywords[i].value, where, comp);
        }
        return err;
    }
    case NodeKind::JoinedStr: return all(cast<JoinedStr>(expr)->values, comp);
    case NodeKind::FormattedValue: {
        FormattedValue*         n   = cast<FormattedValue>(expr);
        AnnotationScopeError err = annotation_scope_error(n->value, where, comp);
        return err.message.empty() ? annotation_scope_error(n->format_spec, where, comp) : err;
    }
    case NodeKind::Attribute: return annotation_scope_error(cast<Attribute>(expr)->value, where, comp);
    case NodeKind::Subscript: {
        Subscript*              n   = cast<Subscript>(expr);
        AnnotationScopeError err = annotation_scope_error(n->value, where, comp);
        return err.message.empty() ? annotation_scope_error(n->slice, where, comp) : err;
    }
    case NodeKind::Starred: return annotation_scope_error(cast<Starred>(expr)->value, where, comp);
    case NodeKind::Slice: {
        Slice*                 n   = cast<Slice>(expr);
        AnnotationScopeError err = opt(n->lower);
        if (err.message.empty()) {
            err = opt(n->upper);
        }
        return err.message.empty() ? opt(n->step) : err;
    }
    default: return none;
    }
}

// the error of an expression the annotation scope rejects: the record points at the offending
// expression (the caret of the printer and the range of the diagnostic are under it), not at the
// statement it was found in. A node that spans several lines has no single caret: the error is
// reported where the parser stopped (the token it received) instead
static void annotation_scope_throw(Parser& parser,
                                   AnnotationScopeError const& forbidden,
                                   Node* stmt,
                                   lython::CodeLocation const& loc) {
    ParsingError& error = parser.parser_kwerror(loc, "SyntaxError", forbidden.message);
    // the statement is the node the expression was found in (the anchor of the diagnostic)
    add_wip_expr(error, stmt);
    ExprNode* node = forbidden.node;  // the expression the caret is under
    if (node != nullptr && node->lineno > 0 &&
        (!node->end_lineno.has_value() || node->end_lineno.value() == node->lineno)) {
        // the record points at the offending expression
        error.offender = node;
    }
    PARSER_THROW(SyntaxError, error);
}

// the annotations of `def f[T]`, the bases and keywords of `class C[T]`
void Parser::generic_definition_error(Node* stmt, Array<ExprNode*> const& exprs) {
    for (ExprNode* expr: exprs) {
        AnnotationScopeError forbidden = annotation_scope_error(expr, "generic");
        if (!forbidden.message.empty()) {
            annotation_scope_throw(*this, forbidden, stmt, LOC);
        }
    }
}

// type_param: NAME [':' expression] | '*' NAME | '**' NAME
// (type X[T] = ..., def f[T](), class C[T])
void Parser::parse_type_params(Node* stmt, Array<TypeParam>& type_params, int depth) {
    expect_token(tok_square, true, stmt, LOC);
    while (token().type() != ']') {
        TypeParam param;
        if (is_operator(token(), "*")) {
            param.kind = TypeParam::TypeVarTuple;
            next_token();
        } else if (is_operator(token(), "**")) {
            param.kind = TypeParam::ParamSpec;
            next_token();
        }
        param.name = get_identifier();
        expect_token(tok_identifier, true, stmt, LOC);

        if (param.kind == TypeParam::TypeVar && (token().type() == ':' || token().type() == tok_annassign)) {
            next_token();
            param.bound = parse_expression(stmt, depth + 1);

            // the bound is evaluated by a function of its own (see the lowering)
            AnnotationScopeError forbidden = annotation_scope_error(param.bound, "TypeVar bound");
            if (!forbidden.message.empty()) {
                annotation_scope_throw(*this, forbidden, stmt, LOC);
            }
        }
        type_params.push_back(param);

        if (token().type() != ',') {
            break;
        }
        next_token();
    }
    if (type_params.empty()) {
        // type X[] = int
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", "Type parameter list cannot be empty");
        add_wip_expr(error, stmt);
        PARSER_THROW(SyntaxError, error);
    }
    expect_token(']', true, stmt, LOC);
}

// type_alias: "type" NAME [type_params] '=' expression
// type_params: '[' ','.type_param+ [','] ']'
// type_param: NAME [':' expression] | '*' NAME | '**' NAME
StmtNode* Parser::parse_typealias(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<TypeAlias>();
    start_code_loc(stmt, token());
    next_token();  // type

    stmt->name = get_identifier();
    expect_token(tok_identifier, true, stmt, LOC);

    if (token().type() == '[') {
        parse_type_params(stmt, stmt->type_params, depth);
    }

    expect_token(tok_assign, true, stmt, LOC);
    stmt->value = parse_expression(stmt, depth + 1);

    // the value is evaluated by a function of its own (see the lowering)
    AnnotationScopeError forbidden = annotation_scope_error(stmt->value, "type alias");
    if (!forbidden.message.empty()) {
        annotation_scope_throw(*this, forbidden, stmt, LOC);
    }
    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_nonlocal(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Nonlocal>();
    start_code_loc(stmt, token());
    next_token();

    while (token().type() != tok_newline) {
        stmt->names.push_back(get_identifier());
        expect_token(tok_identifier, true, parent, LOC);

        if (token().type() == ',') {
            next_token();
        } else {
            break;
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_return(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Return>();
    start_code_loc(stmt, token());
    next_token();

    if (!is_tok_simple_statement_ender()) {
        stmt->value = parse_expression(stmt, depth + 1, true);
        end_code_loc(stmt);
    } else {
        // the newline ending a bare `raise` / `return` is left to the caller: in an inline body
        // (`except E: raise`) it can be followed by a dedent
        end_code_loc(stmt);
    }

    TRACE_END();
    return stmt;
}

StmtNode* Parser::parse_del(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Delete>();
    start_code_loc(stmt, token());

    next_token();  // eat del

    // `del a, b; print(1)` the `;` ends the targets
    while (true) {
        auto expr = parse_expression(stmt, depth + 1);
        stmt->targets.push_back(expr);

        if (token().type() != ',') {
            break;
        }
        next_token();

        // trailing comma: `del a,`
        if (is_tok_simple_statement_ender()) {
            break;
        }
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_pass(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Pass>();
    start_code_loc(stmt, token());
    end_code_loc(stmt, token());
    next_token();
    return stmt;
}

StmtNode* Parser::parse_break(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Break>();
    start_code_loc(stmt, token());
    end_code_loc(stmt, token());
    next_token();
    return stmt;
}

StmtNode* Parser::parse_continue(Node* parent, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Continue>();
    start_code_loc(stmt, token());
    end_code_loc(stmt, token());
    next_token();
    return stmt;
}

// Statement_2
// The target of an assignment was parsed before its statement existed:
// the statement owns it (errors on the target find their statement) and starts at it
void Parser::adopt_target(StmtNode* stmt, ExprNode* target) {
    start_code_loc(stmt, token());
    if (target != nullptr) {
        target->move(stmt);
        if (target->lineno > 0) {
            start_from(stmt, target);
        }
    }
}

StmtNode* Parser::parse_assign(Node* parent, ExprNode* expr, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<Assign>();
    set_context(expr, ExprContext::Store);
    stmt->targets.push_back(expr);
    adopt_target(stmt, expr);
    next_token();

    stmt->value = parse_expression(stmt, depth + 1, true);

    // a = b = value: what we parsed was another target
    while (token().type() == tok_assign) {
        set_context(stmt->value, ExprContext::Store);
        stmt->targets.push_back(stmt->value);
        next_token();
        stmt->value = parse_expression(stmt, depth + 1, true);
    }

    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_augassign(Node* parent, ExprNode* expr, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<AugAssign>();

    // this is a load-store
    // set_context(expr, ExprContext::Load);
    stmt->target = expr;
    adopt_target(stmt, expr);

    auto conf = get_operator_config(token());
    stmt->op  = conf.binarykind;
    next_token();

    stmt->value = parse_expression(stmt, depth + 1);
    end_code_loc(stmt);
    return stmt;
}

StmtNode* Parser::parse_annassign(Node* parent, ExprNode* expr, int depth) {
    TRACE_START();

    auto stmt = parent->new_object<AnnAssign>();
    set_context(expr, ExprContext::Store);
    stmt->target = expr;
    adopt_target(stmt, expr);
    next_token();

    stmt->annotation = parse_expression(stmt, depth + 1);

    if (token().type() == tok_assign) {
        expect_token(tok_assign, true, stmt, LOC);
        stmt->value = parse_expression(stmt, depth + 1);
    }

    end_code_loc(stmt);
    return stmt;
}

// parse_expression_1
ExprNode* Parser::parse_name(Node* parent, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Name>();
    start_code_loc(expr, token());

    expr->id  = get_identifier();
    expr->ctx = context();

    end_code_loc(expr, token());
    expect_token(tok_identifier, true, expr, LOC);
    return expr;
}

#define LY_UINT64_MAX sizeof("18446744073709551615") / sizeof(char)
#define LY_UINT32_MAX sizeof("4294967295") / sizeof(char)
#define LY_UINT16_MAX sizeof("65535") / sizeof(char)
#define LY_UINT8_MAX  sizeof("255") / sizeof(char)

// +1 char for the minus
#define LY_INT64_MAX sizeof("9223372036854775807") / sizeof(char)
#define LY_INT32_MAX sizeof("2147483647") / sizeof(char)
#define LY_INT16_MAX sizeof("32767") / sizeof(char)
#define LY_INT8_MAX  sizeof("255") / sizeof(char)

bool Parser::is_valid_value() {
    switch (token().type()) {
    case tok_string:
    case tok_docstring:
    case tok_int:
    case tok_float:
    case tok_imaginary:
    case tok_ellipsis:
    case tok_none:
    case tok_true:
    case tok_false: return true;
    }

    return false;
}

Value Parser::get_value(Node* parent) {
    auto value_error = [&](String const& message) {
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", message);
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    };

    if (!is_valid_value()) {
        value_error("Value is out of range");
    }

    String const& text = token().identifier();
    String        error;

    switch (token().type()) {

    case tok_string:
    case tok_docstring: {
        return make_value<String>(text);
    }
    case tok_int: {
        // int32 when it fits, then int64, then uint64
        Value value;
        if (!parse_int_literal(text, value, error)) {
            value_error(error);
        }
        return value;
    }
    case tok_float: {
        float64 value = 0;
        if (!parse_float_literal(text, value, error)) {
            value_error(error);
        }
        return make_value<float64>(value);
    }
    case tok_imaginary: {
        float64 value = 0;
        if (!parse_float_literal(text.substr(0, text.size() - 1), value, error)) {
            value_error(error);
        }
        return make_imaginary(value);
    }
    case tok_ellipsis: return make_ellipsis();

    case tok_none: return make_value<_None>();

    case tok_true: return make_value<bool>(true);

    case tok_false: return make_value<bool>(false);
    }

    return make_value<_None>();
}

ExprNode* Parser::parse_constant(Node* parent, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Constant>();
    start_code_loc(expr, token());

    expr->value = get_value(expr);

    // keep the literal as written so it is printed back the same way
    switch (token().type()) {
    case tok_string:
    case tok_docstring: expr->source = token().source(); break;
    case tok_int:
    case tok_float:
    case tok_imaginary: expr->source = token().identifier(); break;
    default: break;
    }

    end_code_loc(expr, token());
    next_token();
    return expr;
}

ExprNode* Parser::parse_await(Node* parent, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Await>();
    start_code_loc(expr, token());
    next_token();

    // await binds tighter than the binary operators: await x + 1 => (await x) + 1
    expr->value = parse_operand(expr, depth + 1);
    end_code_loc(expr);
    return expr;
}

ExprNode* Parser::parse_yield(Node* parent, int depth) {
    TRACE_START();

    if (peek_token().type() == tok_from) {
        return parse_yield_from(parent, depth);
    }

    // the function is a generator, sema needs to know it before analysing its body
    if (!function_stack.empty()) {
        function_stack.back()->generator = true;
    }

    auto expr = parent->new_object<Yield>();
    start_code_loc(expr, token());
    next_token();

    // a bare `yield` ends with its statement or its parentheses: `x = yield; f((yield))`
    // `x = yield = 1` (an invalid target, reported by sema)
    if (!is_tok_simple_statement_ender() && !in(token().type(), ')', ']', '}', tok_assign)) {
        expr->value = parse_expression(expr, depth + 1, true);
        end_code_loc(expr);
    } else {
        // the newline is left to the statement (`if x: yield` can be followed by a dedent)
        end_code_loc(expr);
    }

    return expr;
}

ExprNode* Parser::parse_yield_from(Node* parent, int depth) {
    TRACE_START();

    if (!function_stack.empty()) {
        function_stack.back()->generator = true;
    }

    auto expr = parent->new_object<YieldFrom>();
    start_code_loc(expr, token());
    next_token();  // eat yield

    expect_token(tok_from, true, expr, LOC);
    expr->value = parse_expression(expr, depth + 1);
    end_code_loc(expr);
    return expr;
}

bool is_star(Token const& tok) { return tok.type() == tok_operator && tok.operator_name() == "*"; }

bool is_starstar(Token const& tok) {
    return tok.type() == tok_operator && tok.operator_name() == "**";
}

Arguments Parser::parse_arguments(Node* parent, char kind, int depth) {
    TRACE_START();

    Arguments args;
    // ArgumentKind kind = ArgumentKind::Regular;
    //

    bool keywords = false;

    // def f(...): the first line of each element (the markers `/` and `*` included)
    int        open_line = kind == ')' ? _last_token.line() : -1;
    Array<int> starts;

    while (token().type() != kind) {
        ExprNode* value = nullptr;

        Arg arg;

        bool vararg = false;
        bool kwarg  = false;

        if (token().type() == tok_comma) {
            next_token();
        }

        // trailing comma: def f(a, b,):
        if (token().type() == kind) {
            break;
        }

        starts.push_back(token().line());

        if (token().type() == tok_operator && token().identifier() == "/") {
            args.posonlyargs = args.args;
            args.args.clear();
            next_token();
            continue;
        }

        if (is_star(token())) {
            next_token();

            // bare `*`: only keyword arguments from that point onward
            if (token().type() == tok_comma || token().type() == kind) {
                keywords = true;
                continue;
            }
            vararg = true;
        }

        if (is_starstar(token())) {
            next_token();
            kwarg = true;
        }

        // the `*` / `**` of a variadic argument are not part of its arg (python: `*args`)
        Token name_tok = token();

        start_code_loc(&arg, name_tok);
        arg.arg = get_identifier();
        expect_token(tok_identifier, true, parent, LOC);

        if (token().type() == ':' && kind != ':') {
            next_token();
            arg.annotation = parse_expression(parent, depth + 1);
        }

        // python's arg covers the name and the annotation, but not the default value
        end_code_loc(&arg);

        if (token().type() == tok_assign) {
            next_token();
            value = parse_expression(parent, depth + 1);
        }

        if (vararg) {
            args.vararg = arg;
            // only kwargs from that point onward
            keywords = true;
        } else if (kwarg) {
            args.kwarg = arg;
        } else if (!keywords) {
            args.args.push_back(arg);
            if (value) {
                args.defaults.push_back(value);
            }
        } else {
            args.kwonlyargs.push_back(arg);
            // NB: value can be null here
            args.kw_defaults.push_back(value);
        }
    }

    take_bracket_comments(parent, open_line, starts, args.comments);
    expect_token(kind, true, parent, LOC);
    return args;
}

ExprNode* Parser::parse_lambda(Node* parent, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Lambda>();
    start_code_loc(expr, token());
    next_token();

    // z[lambda a=1: a:2]: the `:` ends the default and the body, they are not slices;
    // [x for x in y if (lambda: a if b else c)]: the `if` belongs to the body
    PopGuard _(parsing_context, ParsingContext::None);

    expr->args = parse_arguments(expr, ':', depth + 1);
    expr->body = parse_expression(expr, depth + 1);
    end_code_loc(expr);
    return expr;
}

ExprNode* Parser::parse_starred(Node* parent, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Starred>();
    start_code_loc(expr, token());
    next_token();

    expr->value = parse_expression(expr, depth + 1);
    end_code_loc(expr);
    return expr;
}

void Parser::parse_comprehension(Node* parent, Array<Comprehension>& out, char kind, int depth) {
    TRACE_START();

    PopGuard _(parsing_context, ParsingContext::Comprehension);

    while (token().type() != kind) {
        // [x async for x in aiter()]
        bool is_async = false;
        if (token().type() == tok_async) {
            next_token();
            is_async = true;
        }
        // python gives no location to a comprehension: the span of its clause is kept for
        // the line information of the compiler
        Token start = token();
        expect_token(tok_for, true, parent, LOC);
        Comprehension cmp;
        start_code_loc(&cmp, start);

        cmp.target = parse_star_targets(parent, depth + 1);
        set_context(cmp.target, ExprContext::Store);

        expect_token(tok_in, true, parent, LOC);
        cmp.iter = parse_expression(parent, depth + 1);

        while (token().type() == tok_if) {
            next_token();
            cmp.ifs.push_back(parse_expression(parent, depth + 1));
        }

        cmp.is_async = is_async;
        end_code_loc(&cmp);
        out.push_back(cmp);
    }
}

template <typename Comp>
ExprNode* parse_comprehension(Parser* parser, Node* parent, ExprNode* child, char kind, int depth) {
    auto expr = parent->new_object<Comp>();

    expr->elt = child;
    parser->parse_comprehension(expr, expr->generators, kind, depth);
    parser->end_code_loc(expr, parser->token());

    parser->expect_token(kind, true, parent, LOC);
    return expr;
}

ExprNode* parse_dictcomprehension(
    Parser* parser, Node* parent, ExprNode* key, ExprNode* value, char kind, int depth) {
    auto expr = parent->new_object<DictComp>();

    expr->key   = key;
    expr->value = value;
    parser->parse_comprehension(expr, expr->generators, kind, depth);
    parser->end_code_loc(expr, parser->token());

    parser->expect_token(kind, true, parent, LOC);
    return expr;
}

template <typename Literal>
ExprNode*
parse_literal(Parser* parser, Node* parent, ExprNode* child, char kind, int depth, int open_line) {
    // TRACE_START2(parser->token());

    // This is a tuple
    auto expr = parent->new_object<Literal>();

    if (child) {
        expr->elts.push_back(child);
        // `a, b` starts at its first element (`(a, b)` is set by the caller)
        parser->start_from(expr, child);
    }
    // {a, b, c}
    // [a, b, c]
    // (a, b, c)
    while (true) {
        // trailing comma: [a, b, ]
        if (kind && parser->token().type() == kind) {
            break;
        }

        // trailing comma of a tuple without parenthesis: `x = 1,`  `for a, in b`
        if (!kind) {
            int8 next = parser->token().type();
            if (in(next, tok_newline, tok_eof, tok_comment, tok_assign, tok_in, ')', ']', '}', ':', ';')) {
                break;
            }
        }

        expr->elts.push_back(parser->parse_expression(parent, depth + 1));

        if (parser->token().type() == ',') {
            parser->next_token();
        } else {
            break;
        }
    }

    if (kind) {
        Array<int> starts;
        starts.reserve(expr->elts.size());
        for (ExprNode const* elt: expr->elts) {
            starts.push_back(parser->start_line(elt));
        }
        parser->take_bracket_comments(expr, open_line, starts, expr->comments);
        parser->expect_token(kind, true, expr, LOC);
    }

    parser->end_code_loc(expr);
    // TRACE_END2(parser->token());
    return expr;
}

ExprNode* parse_dictliteral(Parser*   parser,
                            Node*     parent,
                            ExprNode* key,
                            ExprNode* value,
                            char      kind,
                            int       depth,
                            int       open_line) {
    // This is a tuple
    auto expr = parent->new_object<DictExpr>();
    expr->keys.push_back(key);
    expr->values.push_back(value);

    // {a: b, c: d, **e}
    while (parser->token().type() != kind) {
        // dictionary unpacking: the key is null (like python's ast)
        if (is_starstar(parser->token())) {
            parser->next_token();
            expr->keys.push_back(nullptr);
            expr->values.push_back(parser->parse_expression(parent, depth + 1));
        } else {
            expr->keys.push_back(parser->parse_expression(parent, depth + 1));
            parser->expect_token(':', true, expr, LOC);

            expr->values.push_back(parser->parse_expression(parent, depth + 1));
        }

        if (parser->token().type() == ',') {
            parser->next_token();
        } else {
            break;
        }
    }

    // {**a}: the element starts at its value
    Array<int> starts;
    starts.reserve(expr->keys.size());
    for (int i = 0; i < int(expr->keys.size()); i++) {
        ExprNode const* first = expr->keys[i] != nullptr ? expr->keys[i] : expr->values[i];
        starts.push_back(parser->start_line(first));
    }
    parser->take_bracket_comments(expr, open_line, starts, expr->comments);

    parser->expect_token(kind, true, expr, LOC);
    parser->end_code_loc(expr);
    return expr;
}

template <typename Comp, typename Literal>
ExprNode*
parse_comprehension_or_literal(Parser* parser, Node* parent, int tok, char kind, int depth) {
    // Save the start token to set the code loc when we know if this is a tuple or a generator
    auto start_tok = parser->token();
    SHOW_TOK(parser, start_tok);
    parser->expect_token(tok, true, nullptr, LOC);  // eat (  [  {

    // Empty literal: () [] {}
    if (parser->token().type() == kind) {
        ExprNode* empty = nullptr;
        // `[  # c\n]`
        Array<int> none;
        if (tok == '{') {
            DictExpr* dict = parent->new_object<DictExpr>();  // {} is a dict
            parser->take_bracket_comments(dict, start_tok.line(), none, dict->comments);
            empty = dict;
        } else {
            Literal* literal = parent->new_object<Literal>();
            parser->take_bracket_comments(literal, start_tok.line(), none, literal->comments);
            empty = literal;
        }
        // `()` is an atom: python suggests `==` for `f() = ()`
        empty->parenthesized = true;
        parser->start_code_loc(empty, start_tok);
        parser->end_code_loc(empty, parser->token());
        parser->next_token();
        return empty;
    }

    // {**a, ...} dictionary starting with an unpacking
    if (tok == '{' && is_starstar(parser->token())) {
        parser->next_token();
        ExprNode* unpacked = parser->parse_expression(parent, depth + 1);

        if (parser->token().type() == ',') {
            parser->next_token();
        }
        ExprNode* dict =
            parse_dictliteral(parser, parent, nullptr, unpacked, kind, depth, start_tok.line());
        parser->start_code_loc(dict, start_tok);
        return dict;
    }

    // Warning: the parent is wrong but we need to parse the expression right now
    auto      child      = parser->parse_expression(parent, depth + 1);
    ExprNode* value      = nullptr;
    bool      dictionary = false;

    // Dictionary
    if (parser->token().type() == ':') {
        parser->next_token();
        value      = parser->parse_expression(parent, depth + 1);
        dictionary = true;
    }
    // ----

    //
    ExprNode* expr = nullptr;
    // `for` or `async for`
    if (parser->token().type() == tok_for || parser->token().type() == tok_async) {
        // This is generator comprehension
        if (dictionary) {
            expr = parse_dictcomprehension(parser, parent, child, value, kind, depth);
        } else {
            expr = parse_comprehension<Comp>(parser, parent, child, kind, depth);
        }
    } else if (parser->token().type() == ',' || (kind != ')' && parser->token().type() == kind)) {
        // [a, ...]  or single element [a]  {a: b}
        // (a) is not a tuple, it is handled below
        if (parser->token().type() == ',') {
            parser->next_token();
        }

        if (dictionary) {
            expr = parse_dictliteral(parser, parent, child, value, kind, depth, start_tok.line());
        } else {
            expr = parse_literal<Literal>(parser, parent, child, kind, depth, start_tok.line());
        }
    } else {
        // This is not a literal nor a list-comprehension
        // (2 + 1)
        if (kind == ')' && !dictionary) {
            // fixme this miss the call
            auto p = parser->parse_expression_1(parent, child, 0, depth);
            parser->expect_token(')', true, parent, LOC);

            ExprNode* group = p ? p : child;
            parser->set_parenthesized(group, start_tok);
            // `(yield)`, `(a if b else c)`, `(*a)`, `(x for x in y)`: python's parser reads the
            // group as an atom (`bitwise_or`), see ExprNode::parenthesized
            group->parenthesized = true;
            return group;
        }

        kwerror((parser->parsinglog), "Unhandled list-comprehension case");
    }

    if (expr == nullptr) {
        ParsingError& error = parser->parser_kwerror(  //
            LOC,                                       //
            "SyntaxError",                             //
            "Comprehension is null"                    //
        );
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    // fix the things we could not do at the begining
    parser->end_code_loc(expr);
    parser->start_code_loc(expr, start_tok);
    child->move(expr);
    // ----------------------------------------------

    SHOW_TOK(parser, parser->token());
    return expr;
}

// [a, b] or [a for b in c]
ExprNode* Parser::parse_list(Node* parent, int depth) {
    TRACE_START();
    // [x for x in [a if b else c]]: the context of the brackets does not reach their content
    PopGuard _(parsing_context, ParsingContext::None);
    return parse_comprehension_or_literal<ListComp, ListExpr>(
        this, parent, tok_square, ']', depth + 1);
}

// (a, b) or (a for b in c) or (a + b)
ExprNode* Parser::parse_tuple_generator(Node* parent, int depth) {
    TRACE_START();

    // auto expr = parse_expression_primary(parent, depth + 1);

    PopGuard _(parsing_context, ParsingContext::None);
    return parse_comprehension_or_literal<GeneratorExp, TupleExpr>(
        this, parent, tok_parens, ')', depth + 1);
}

// {a, b} or {a for b in c} or {a: b, c: d} or {a: b for a, b in c}
ExprNode* Parser::parse_set_dict(Node* parent, int depth) {
    TRACE_START();
    PopGuard _(parsing_context, ParsingContext::None);
    return parse_comprehension_or_literal<SetComp, SetExpr>(this, parent, tok_curly, '}', depth);
}

ExprNode* Parser::parse_ifexp(Node* parent, ExprNode* primary, int depth) {

    // if is part of the comprehension
    if (parsing_context.size() > 0 &&
        parsing_context[parsing_context.size() - 1] == ParsingContext::Comprehension) {
        return nullptr;
    }

    // body if test else body
    IfExp* expr = parent->new_object<IfExp>();
    start_from(expr, primary);
    next_token();

    primary->move(expr);
    expr->body = primary;

    expr->test = parse_expression(expr, depth + 1);

    expect_token(tok_else, true, expr, LOC);
    expr->orelse = parse_expression(expr, depth + 1);

    end_code_loc(expr);
    return expr;
}

// parse_expression_2
ExprNode* Parser::parse_named_expr(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();

    auto expr    = parent->new_object<NamedExpr>();
    expr->target = primary;

    start_from(expr, primary);
    next_token();

    expr->value = parse_expression(parent, depth + 1);

    end_code_loc(expr);
    return expr;
}

ExprNode* Parser::parse_bool_operator(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();
    return not_implemented_expr(parent);
}
ExprNode* Parser::parse_binary_operator(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();
    return not_implemented_expr(parent);
}
ExprNode* Parser::parse_compare_operator(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();
    return not_implemented_expr(parent);
}
ExprNode* Parser::parse_suffix_unary(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();
    return not_implemented_expr(parent);
}

// python's grammar: the operand of an operator that binds tighter than `not` (a comparison,
// an arithmetic operator, a unary - + ~) cannot be a `not` expression (`-not x`, `a == not b`)
void Parser::reject_not_operand(Node* parent, int precedence) {
    if (token().type() != tok_operator) {
        return;
    }
    OpConfig const& conf = get_operator_config(token());
    if (conf.unarykind == UnaryOperator::Not && precedence > conf.precedence) {
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", "invalid syntax");
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }
}

ExprNode* Parser::parse_prefix_unary(Node* parent, int depth) {
    TRACE_START();
    if (token().operator_name() == "*") {
        return parse_starred(parent, depth);
    }

    auto expr = parent->new_object<UnaryOp>();
    start_code_loc(expr, token());

    auto conf = get_operator_config(token());

    if (conf.unarykind == UnaryOperator::None) {
        ParsingError& error = parser_kwerror(            //
            LOC,                                         //
            "SyntaxError",                               //
            fmtstr("Expected an unary operator not {}",  //
                   str(token())));

        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    next_token();

    // the operand only includes the operators that bind tighter than the unary operator
    //  - a + b     => (-a) + b
    //  - a ** b    => -(a ** b)
    //  not a == b  => not (a == b)
    // the operator table holds the binary precedence of + and -
    // unary + - ~ bind tighter (13), `not` is looser than comparisons (5)
    int unary_precedence = conf.unarykind == UnaryOperator::Not ? conf.precedence : 13;

    expr->op = conf.unarykind;
    reject_not_operand(expr, unary_precedence);
    expr->operand = parse_operators(expr, parse_operand(expr, depth + 1), unary_precedence + 1, depth + 1);

    end_code_loc(expr);
    return expr;
}

Token Parser::parse_call_args(Node*             expr,
                              Array<ExprNode*>& args,
                              Array<Keyword>&   keywords,
                              int               depth,
                              Array<Comment*>*  comments) {
    TRACE_START();
    int open_line = _last_token.line();  // the `(` was eaten

    bool keyword = false;
    while (token().type() != ')') {

        // if not in keyword mode check if next argument is one
        // only peek after an identifier: peeking lexes the next token with the current lexer mode
        // which breaks f-strings: print(f"{a}") would lex the quote outside of the f-string mode
        if (keyword == false && token().type() == tok_identifier) {
            auto lookahead = _lex.peek_token();
            if (lookahead.type() == tok_assign) {
                keyword = true;
            }
        }

        // f(**kwargs)
        if (is_starstar(token())) {
            auto kwarg = Keyword();
            // python's keyword for `**d` covers `**d`, the value included
            start_code_loc(&kwarg, token());
            next_token();
            kwarg.value = parse_expression(expr, depth + 1);
            end_code_loc(&kwarg);
            keywords.push_back(kwarg);
            keyword = true;
        }
        // f(*args)
        else if (is_star(token())) {
            auto star   = expr->new_object<Starred>();
            star->ctx   = ExprContext::Load;
            start_code_loc(star, token());
            next_token();
            star->value = parse_expression(star, depth + 1);
            end_code_loc(star);
            args.push_back(star);
        }
        else if (!keyword) {
            auto arg = parse_expression(expr, depth + 1);

            // f(x for x in y): a generator as only argument does not need parenthesis
            // parse_comprehension eats the closing parenthesis
            if ((token().type() == tok_for || token().type() == tok_async) && args.empty()) {
                auto last = token();
                args.push_back(lython::parse_comprehension<GeneratorExp>(this, expr, arg, ')', depth + 1));
                return last;
            }
            args.push_back(arg);
        } else {
            auto kwarg = Keyword();
            // python's keyword covers `name=value`, the value included
            start_code_loc(&kwarg, token());
            kwarg.arg  = get_identifier();  // <= NB: this checks for tok_identifier
                                            // if not returns a dummy identifier
            expect_token(tok_identifier, true, expr, LOC);
            expect_token(tok_assign, true, expr, LOC);

            kwarg.value = parse_expression(expr, depth + 1);
            end_code_loc(&kwarg);
            keywords.push_back(kwarg);
        }

        if (token().type() == ',') {
            next_token();
        } else {
            break;
        }
    }

    if (comments != nullptr) {
        // the printed order: the positional arguments then the keywords
        Array<int> starts;
        starts.reserve(args.size() + keywords.size());
        for (ExprNode const* arg: args) {
            starts.push_back(start_line(arg));
        }
        for (Keyword const& kw: keywords) {
            starts.push_back(kw.lineno);
        }
        take_bracket_comments(expr, open_line, starts, *comments);
    }

    auto last = token();
    expect_token(')', true, expr, LOC);
    return last;
}

ExprNode* Parser::parse_call(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();

    auto expr = parent->new_object<Call>();
    expr->func = primary;
    start_from(expr, primary);

    Token open = token();
    expect_token(tok_parens, true, expr, LOC);

    // [x for x in f(a if b else c)]: the context of the brackets does not reach the arguments
    PopGuard _(parsing_context, ParsingContext::None);
    parse_call_args(expr, expr->args, expr->keywords, depth + 1, &expr->comments);
    end_code_loc(expr);

    // f(x for x in y): the generator spans the parentheses of the call (like python)
    if (expr->args.size() == 1 && expr->keywords.empty()) {
        if (GeneratorExp* gen = cast<GeneratorExp>(expr->args[0])) {
            if (gen->lineno < 0) {
                start_code_loc(gen, open);
                end_code_loc(gen);
            }
        }
    }

    TRACE_END();
    return expr;
}

ExprNode* Parser::parse_attribute(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();

    auto expr   = parent->new_object<Attribute>();
    expr->value = primary;
    start_from(expr, primary);
    next_token();

    expr->attr = get_identifier();

    end_code_loc(expr, token());
    expect_token(tok_identifier, true, expr, LOC);

    // expr->ctx = ;
    return expr;
}

ExprNode* Parser::parse_subscript(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();

    auto expr   = parent->new_object<Subscript>();
    expr->value = primary;

    start_from(expr, primary);
    expect_token(tok_square, true, expr, LOC);

    // We do not allocate the TupleExpr unless required
    Array<ExprNode*> elts;
    // a[1,] is the tuple (1,)
    bool trailing_comma = false;
    // a[*b] is the tuple (*b,)
    bool starred = false;

    // a[2:3]       => Slice(2, 3)
    // a[1:2, 2:3]  => Tuple(Slice(1, 2), Slice(2, 3))
    // a[1:2, 2:3]  => Tuple(Slice(1, 2), Slice(2, 3))
    // a[1, 2, 3]   => Tuple(1, 2, 3)
    //
    {
        PopGuard _(parsing_context, ParsingContext::Slice);

        while (token().type() != ']') {
            // slice without lower bound: a[:2]
            if (token().type() == ':') {
                elts.push_back(parse_slice(expr, nullptr, depth + 1));
            } else {
                elts.push_back(parse_expression(expr, depth + 1));
            }
            starred = starred || elts[int(elts.size()) - 1]->kind == NodeKind::Starred;

            if (token().type() == ',') {
                trailing_comma = true;
                next_token();
            } else {
                trailing_comma = false;
                expect_token(']', true, expr, LOC);
                break;
            }
        }
        // the loop stopped on the `]` that follows a trailing comma
        if (trailing_comma) {
            expect_token(']', true, expr, LOC);
        }
    }

    if (elts.size() == 0) {
        ParsingError& error = parser_kwerror(        //
            LOC,                                     //
            "SyntaxError",                           //
            "Substript needs at least one argument"  //
        );
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    if (elts.size() == 1 && !trailing_comma && !starred) {
        expr->slice = elts[0];
    } else if (elts.size() > 0) {
        auto tuple  = expr->new_object<TupleExpr>();
        tuple->elts = elts;
        for (ExprNode* elt: elts) {
            elt->move(tuple);
        }
        // the tuple spans its elements: a[1, 2] => `1, 2`
        start_from(tuple, elts[0]);
        end_from(tuple, elts[int(elts.size()) - 1]);
        expr->slice = tuple;
    }

    end_code_loc(expr);
    return expr;
}

void Parser::error_recovery(ParsingError* error) {
    while (!in(token().type(), tok_newline, tok_eof)) {
        error->remaining.push_back(token());
        next_token();
    }
    error->line = currentline.line();

    if (error->line.size() > 0) {
        Token const& start = error->line[0];
        Token const& end   = error->line[int(error->line.size() - 1)];

        // then we got a new line
        // (the received token can be the first or the last token of the line: `€ = 1`)
        Token& received = error->received_token;
        bool   at_end   = in(received.type(), tok_newline, tok_eof, tok_desindent);
        if (at_end && received.isafter(end)) {
            // the statement ended too early: right after its last token (python's `^`)
            error->received_token = Token(tok_eof, end.line(), end.end_col());
        } else if (received.isbefore(start) || received.isafter(end)) {
            error->received_token = end;
        }
    } else {
        kwerror((this->parsinglog), "Was not able to retrieve the tok line for an error");
    }
}

ExprNode* Parser::parse_slice(Node* parent, ExprNode* primary, int depth) {
    TRACE_START();

    if (!allow_slice()) {
        ParsingError& error = parser_kwerror(       //
            LOC,                                    //
            "SyntaxError",                          //
            "Slice is not allowed in this context"  //
        );
        add_wip_expr(error, primary);
        PARSER_THROW(SyntaxError, error);

        // fallback to primary
        return primary;
    }

    auto expr = parent->new_object<Slice>();
    start_code_loc(expr, token());

    if (primary != nullptr) {
        expr->lower = primary;
        start_from(expr, primary);
    }
    expect_token(':', true, expr, LOC);

    // every part of a slice is optional: a[:], a[1:], a[::2]
    auto slice_part_end = [this]() {
        int tok = token().type();
        return tok == ':' || tok == ']' || tok == ',';
    };

    // a[1:8:2] the `:` after the upper bound is not a new slice
    PopGuard _(parsing_context, ParsingContext::None);

    if (!slice_part_end()) {
        expr->upper = parse_expression(expr, depth + 1);
    }

    if (token().type() == ':') {
        next_token();
        if (!slice_part_end()) {
            expr->step = parse_expression(expr, depth + 1);
        }
    }
    end_code_loc(expr);
    return expr;
}

void set_decorators(StmtNode* stmt, Array<Decorator>& decorators) {
    if (decorators.size() > 0) {
        if (stmt->kind == NodeKind::FunctionDef) {
            auto fun            = cast<FunctionDef>(stmt);
            fun->decorator_list = decorators;

        } else if (stmt->kind == NodeKind::ClassDef) {
            auto cls            = cast<ClassDef>(stmt);
            cls->decorator_list = decorators;
        }
    }
}

StmtNode* Parser::parse_statement(Node* parent, int depth) {

    TRACE_START();

    Array<Decorator> decorators;
    // `@` at the start of a statement is a decorator (the lexer gives an operator)
    while (token().type() == tok_decorator || is_operator(token(), "@")) {
        next_token();

        Comment* comment = nullptr;
        auto     fun     = parse_expression(parent, depth);

        if (token().type() == tok_comment) {
            comment = parse_comment(fun, depth);
        }

        decorators.emplace_back(fun, comment);

        if (token().type() == tok_newline) {
            next_token();
        }
    }

    auto stmt = parse_statement_primary(parent, depth + 1);
    set_decorators(stmt, decorators);

    if (token().type() != ';') {
        TRACE_END();
        return stmt;
    }

    Array<StmtNode*> body;
    body.push_back(stmt);

    while (token().type() == ';') {
        next_token();

        if (is_tok_statement_ender()) {
            break;
        }

        // compound statements cannot follow a `;`: `x = 1; if x: pass`
        if (in(token().type(), tok_def, tok_class, tok_if, tok_for, tok_while, tok_with, tok_try,
               tok_async, tok_decorator) ||
            is_match_statement()) {
            ParsingError& error = parser_kwerror(LOC, "SyntaxError", "invalid syntax");
            add_wip_expr(error, parent);
            PARSER_THROW(SyntaxError, error);
        }

        stmt = parse_statement_primary(parent, depth + 1);
        body.push_back(stmt);
    }

    stmt = nullptr;
    if (body.size() == 1) {
        stmt = body[0];
    } else {
        auto inlinestmt  = parent->new_object<Inline>();
        inlinestmt->body = body;
        stmt             = inlinestmt;
    }

    TRACE_END();
    return stmt;
}

StmtNode* Parser::parse_yield_stmt(Node* parent, int depth) {
    // yield is an expression in the AST but it can be parsed
    // as simple_statement or an expression
    auto stmt            = parent->new_object<Expr>();
    stmt->value          = parse_yield(stmt, depth);
    stmt->lineno         = stmt->value->lineno;
    stmt->col_offset     = stmt->value->col_offset;
    stmt->end_lineno     = stmt->value->end_lineno;
    stmt->end_col_offset = stmt->value->end_col_offset;
    return stmt;
}

StmtNode* Parser::parse_comment_stmt(Node* parent, int depth) {
    Expr* comment_stmt = parent->new_object<Expr>();

    // the column of the `#` (the text of the token starts after it)
    Token tok = token();
    start_code_loc(comment_stmt, tok);
    end_code_loc(comment_stmt, tok);
    comment_stmt->col_offset = std::max(0, tok.begin_col() - 1);

    ExprNode* comment = parse_comment(comment_stmt, depth);
    comment->lineno         = comment_stmt->lineno;
    comment->col_offset     = comment_stmt->col_offset;
    comment->end_lineno     = comment_stmt->end_lineno;
    comment->end_col_offset = comment_stmt->end_col_offset;

    comment_stmt->value = comment;

    expect_tokens({tok_newline, tok_eof}, true, comment_stmt, LOC);
    return comment_stmt;
}

StmtNode* Parser::parse_statement_primary(Node* parent, int depth) {
    TRACE_START();

    if (previous == token()) {
        ParsingError& error = parser_kwerror(                        //
            LOC,                                                     //
            "SyntaxError",                                           //
            fmtstr("Unhandled token {} `{}` previous tok was `{}`",  //
                   token().type(),                                   //
                   str(token()),                                     //
                   str(previous)                                     //
                   )                                                 //
        );
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    } else {
        previous = token();
    }

    // Statement we can guess rightaway from the current token we are seeing
    switch (token().type()) {
        // clang-format off

    // Small Statement
    // >>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>
    // assignment:
    //     | NAME ':' expression ['=' annotated_rhs ]
    //     | single_target ':' expression ['=' annotated_rhs ]
    //     | (star_targets '=' )+ (yield_expr | star_expressions) !'=' [TYPE_COMMENT]
    //     | single_target augassign ~ (yield_expr | star_expressions)
    //
    // single_target:
    //     | single_subscript_attribute_target
    //     | NAME
    //     | '(' single_target ')'
    //
    // single_subscript_attribute_target:
    //     | t_primary '.' NAME !t_lookahead
    //     | t_primary '[' slices ']' !t_lookahead
    //
    // star_targets:
    //     | star_target !','
    //     | star_target (',' star_target )* [',']

    // star_target:
    //     | '*' (!'*' star_target)
    //     | target_with_star_atom
    // target_with_star_atom:
    //     | t_primary '.' NAME !t_lookahead
    //     | t_primary '[' slices ']' !t_lookahead
    //     | star_atom
    // star_atom:
    //     | NAME
    //     | '(' target_with_star_atom ')'
    //     | '(' [star_targets_tuple_seq] ')'
    //     | '[' [star_targets_list_seq] ']'
    // star_targets_list_seq: ','.star_target+ [',']
    // star_targets_tuple_seq:
    //     | star_target (',' star_target )+ [',']
    //     | star_target ','

    // star_expressions
    //

    // clang-format on
    case tok_comment: return parse_comment_stmt(parent, depth + 1);
    case tok_return: return parse_return(parent, depth + 1);
    case tok_import: return parse_import(parent, depth + 1);
    case tok_from: return parse_import_from(parent, depth + 1);
    case tok_raise: return parse_raise(parent, depth + 1);
    case tok_pass: return parse_pass(parent, depth + 1);
    case tok_del: return parse_del(parent, depth + 1);
    case tok_yield: return parse_yield_stmt(parent, depth + 1);
    case tok_assert: return parse_assert(parent, depth + 1);
    case tok_break: return parse_break(parent, depth + 1);
    case tok_continue: return parse_continue(parent, depth + 1);
    case tok_global: return parse_global(parent, depth + 1);
    case tok_nonlocal: return parse_nonlocal(parent, depth + 1);
    // `type` is a soft keyword: `type X = int`, but `type = 1`, `type(x)`
    case tok_identifier:
        if (token().identifier() == "type" && peek_token().type() == tok_identifier) {
            return parse_typealias(parent, depth + 1);
        }
        if (is_match_statement()) {
            return parse_match(parent, depth + 1);
        }
        break;
    // <<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<

    // Compound Statement
    // >>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>
    // def <name>(...
    case tok_def: return parse_function_def(parent, false, depth + 1);
    // async def <name>(...
    // async def, async for, async with
    case tok_async: {
        int8 next = peek_token().type();
        if (next == tok_for) {
            next_token();
            return parse_for(parent, depth + 1, true);
        }
        if (next == tok_with) {
            next_token();
            return parse_with(parent, depth + 1, true);
        }
        return parse_function_def(parent, true, depth + 1);
    }
    case tok_if: return parse_if_alt(parent, depth + 1);
    case tok_class: return parse_class_def(parent, depth + 1);
    case tok_with: return parse_with(parent, depth + 1);

    // Async for: only valid inside async function
    case tok_for: return parse_for(parent, depth + 1);
    case tok_try: return parse_try(parent, depth + 1);
    case tok_while: return parse_while(parent, depth + 1);
    }

    bool parenthesized = token().type() == tok_parens;
    auto expr          = parse_expression(parent, depth + 1);
    TRACE_START();

    // allow unpacking
    // promote to a tuple expression
    if (token().type() == tok_comma) {
        next_token();
        expr = parse_literal<TupleExpr>(this, parent, expr, 0, depth + 1);
    }

    switch (token().type()) {
    // <expr> = <>
    case tok_assign: return parse_assign(parent, expr, depth + 1);
    // <expr> += <>
    case tok_augassign: return parse_augassign(parent, expr, depth + 1);
    // <expr>: type = <>
    case ':':
    case tok_annassign: {
        StmtNode* stmt = parse_annassign(parent, expr, depth + 1);
        // `x: int` annotates the name, `(x): int` does not (python's `simple`)
        if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
            ann->simple = !parenthesized && cast<Name>(expr) != nullptr ? 1 : 0;
        }
        return stmt;
    }
    }

    // fallback to standard expression, it spans its value
    // TODO: a parenthesized value starts at its `(` (python), not at the value
    auto stmt_expr            = parent->new_object<Expr>();
    stmt_expr->value          = expr;
    stmt_expr->lineno         = expr->lineno;
    stmt_expr->col_offset     = expr->col_offset;
    stmt_expr->end_lineno     = expr->end_lineno;
    stmt_expr->end_col_offset = expr->end_col_offset;
    TRACE_END();
    return stmt_expr;
}

// Precedence climbing method
// I liked shunting yard algorithm better has it was not recursive
// but it got issues with some edge cases.
//
// https://en.wikipedia.org/wiki/Operator-precedence_parser#:~:text=The%20precedence%20climbing%20method%20is%20a%20compact%2C%20efficient%2C,in%20EBNF%20format%20will%20usually%20look%20like%20this%3A
ExprNode* Parser::parse_operators(Node* og_parent, ExprNode* lhs, int min_precedence, int depth) {
    TRACE_START();

    ParserDepthGuard guard(nesting_depth);
    if (nesting_depth > max_ast_depth || stack_exhausted()) {
        ParsingError& error = parser_kwerror(
            LOC, "MemoryError", "Parser stack overflowed - Python source too complex to parse");
        PARSER_THROW(SyntaxError, error);
    }

    Node*    parent = og_parent;
    BinOp*   binop  = nullptr;
    Compare* comp   = nullptr;
    BoolOp*  boolop = nullptr;

    // FIXME: For error reporting we need to catch th error here and build the partia expression
    while (true) {
        Token           lookahead = token();
        OpConfig const& op_conf   = get_operator_config(lookahead);
        int             oppred    = op_conf.precedence;

        if (op_conf.type == tok_eof) {
            return lhs;
        }

        // lookahead is a binary operator whose precedence is >= min_precedence
        if (!(is_binary_operator_family(op_conf) && oppred >= min_precedence)) {
            break;
        }

        // we are going to build the operator for sure
        // create the operator right away so we can use save what we have so far for error reporting
        if (op_conf.binarykind != BinaryOperator::None) {
            binop       = parent->new_object<BinOp>();
            binop->left = lhs;
            binop->op   = op_conf.binarykind;
            start_from(binop, lhs);

            parent = binop;
        }

        else if (op_conf.cmpkind != CmpOperator::None) {
            // parent is a Comparison (1 < ?expr < ) and we are doing chained comparison
            // a < b < c: continue the chain only if the left hand side is the comparison
            // a < (b < c) is a new comparison
            Compare* lhs_parent = cast<Compare>(parent);
            if (lhs_parent != nullptr && lhs == lhs_parent) {
                comp = lhs_parent;
                comp->ops.push_back(op_conf.cmpkind);
            } else {
                comp       = parent->new_object<Compare>();
                comp->left = lhs;
                comp->ops.push_back(op_conf.cmpkind);
                start_from(comp, lhs);
            }

            parent = comp;
        }

        else if (op_conf.boolkind != BoolOperator::None) {
            BoolOp* lhs_parent = cast<BoolOp>(parent);

            // a and b and c: extend the boolop only if the left hand side is the boolop
            if (lhs_parent != nullptr && lhs_parent->op == op_conf.boolkind && lhs == lhs_parent) {
                boolop = lhs_parent;
                boolop->opcount += 1;
            } else {
                boolop          = parent->new_object<BoolOp>();
                boolop->op      = op_conf.boolkind;
                boolop->values  = {lhs};
                boolop->opcount = 1;
                start_from(boolop, lhs);
            }

            parent = boolop;
        }

        next_token();
        // in the case of 1 < 2 < 3

        // `not x` binds looser than the comparisons: `1 is not not 2`, `a + not b` are invalid
        reject_not_operand(parent, oppred);

        // Only parse the operand, the operators are handled by the precedence climbing
        auto* rhs = parse_operand(parent, depth);
        lookahead = token();

        auto lookconf    = get_operator_config(lookahead);
        auto lookpred    = lookconf.precedence;
        auto right_assoc = !lookconf.left_associative;

        // lookahead is a binary operator whose precedence is greater
        // than op's, or a right-associative operator
        // whose precedence is equal to op's
        while (is_binary_operator_family(lookconf) &&
               (lookpred > oppred || (right_assoc && lookpred == oppred))) {
            rhs = parse_operators(parent, rhs, lookpred > oppred ? oppred + 1 : oppred, depth + 1);

            lookahead = token();

            lookconf    = get_operator_config(lookahead);
            lookpred    = lookconf.precedence;
            right_assoc = !lookconf.left_associative;
        }

        // the result of applying op with operands lhs and rhs
        if (op_conf.binarykind != BinaryOperator::None) {
            binop->right = rhs;
            lhs          = binop;
            end_code_loc(binop);
        } else if (op_conf.cmpkind != CmpOperator::None) {
            // rhs can be comp if it was a nested comparison
            // but it does not have to be
            if (rhs != comp) {
                comp->safe_comparator_add(rhs);
            }
            //
            lhs = comp;
            end_code_loc(comp);

        } else if (op_conf.boolkind != BoolOperator::None) {
            if (rhs != boolop) {
                boolop->values.push_back(rhs);
            }
            lhs = boolop;
            end_code_loc(boolop);
        } else {
            kwerror((this->parsinglog), "unknow operator {}", str(op_conf));
        }
    }

    TRACE_END();
    return lhs;
}

Comment* Parser::parse_comment(Node* parent, int depth) {
    TRACE_START();

    Comment* com = parent->new_object<Comment>();
    lyassert(token().type() == tok_comment, "Need a comment token");

    com->comment = token().identifier();
    next_token();

    // while (!in(token().type(), tok_newline, tok_eof)) {
    //     com->tokens.push_back(token());
    //     next_token();
    // }

    return com;
}

// Primary expression followed by its postfix operations: call, attribute, subscript
// a.b(c)[d]
ExprNode* Parser::parse_operand(Node* parent, int depth) {
    ExprNode* expr = parse_expression_primary(parent, depth);

    while (expr != nullptr) {
        switch (token().type()) {
        case tok_parens: expr = parse_call(parent, expr, depth); break;
        case tok_dot: expr = parse_attribute(parent, expr, depth); break;
        case tok_square: expr = parse_subscript(parent, expr, depth); break;
        default: return expr;
        }
    }
    return expr;
}

ExprNode* Parser::parse_expression(Node* parent, int depth, bool comma) {
    TRACE_START();

    // the recursion that does not go through parse_expression_primary (`a if b else c if ...`,
    // `a ** b ** ...`) is bounded by max_ast_depth (WebAssembly: the JS stack, recursion.h)
    ParserDepthGuard guard(nesting_depth);
    if (nesting_depth > max_ast_depth) {
        ParsingError& error = parser_kwerror(
            LOC, "MemoryError", "Parser stack overflowed - Python source too complex to parse");
        PARSER_THROW(SyntaxError, error);
    }

    // parse primary
    auto primary = parse_expression_primary(parent, depth);

    ExprNode* expr = primary;
    while (expr != nullptr) {
        primary = expr;
        expr    = parse_expression_1(parent, primary, 0, depth, comma);
    }

    return primary;
}

// Expression we can guess rightaway from the current token we are seeing
ExprNode* Parser::parse_expression_primary(Node* parent, int depth) {
    // the nested expressions (-(-(-x)), a if b else c if ...) recurse: like python, a
    // nesting deeper than the parser stack is an error (python's MAXSTACK), the C stack
    // must not overflow
    ParserDepthGuard guard(expression_depth);

    if (expression_depth > max_expression_depth || stack_exhausted()) {
        ParsingError& error = parser_kwerror(
            LOC, "MemoryError", "Parser stack overflowed - Python source too complex to parse");
        PARSER_THROW(SyntaxError, error);
    }

    switch (token().type()) {
    // await <expr>
    case tok_await: return parse_await(parent, depth);

    // yield from <expr>
    // yield <expr>
    case tok_yield_from:
    case tok_yield: return parse_yield(parent, depth);

    // atom:
    // >>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>
    // Name: <identifier>
    case tok_identifier: return parse_name(parent, depth);

    case tok_none:
    case tok_true:
    case tok_false:
    case tok_int:
    case tok_float:
    case tok_imaginary:
    case tok_ellipsis: return parse_constant(parent, depth);

    // "a", b"a", f"{a}", "a" "b" f"{c}"
    case tok_docstring:
    case tok_string:
    case tok_formatstr:
    case tok_fstring: return parse_strings(parent, depth);

    // List: [a, b]
    // Comprehension [a for a in b]
    case tok_square: return parse_list(parent, depth);

    // Tuple: (a, b)
    // Generator Comprehension: (a for a in b)
    // can be (1 + b)
    case tok_parens: return parse_tuple_generator(parent, depth);

    // Set: {a, b}
    // Comprehension {a for a in b}
    //      OR
    // Dict: {a : b}
    // Comprehension {a: b for a, b in c}
    case tok_curly: return parse_set_dict(parent, depth);

    // TODO: add elipsis

    // <<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<
    // lambda <name>:
    case tok_lambda: return parse_lambda(parent, depth);

    // not python syntax
    // if <expr> else <expr>
    case tok_if: {
        if (with_extension)
            return parse_ifexp_ext(parent, depth);
    }

    // *<expr>
    case tok_star: return parse_prefix_unary(parent, depth);
    case tok_operator:
        // <Tag ...> inline XML (JSX like) extension
        if (token().operator_name() == "<" || token().operator_name() == "<>") {
            return parse_xml(parent, depth);
        }
        return parse_prefix_unary(parent, depth);
    }

    // Left Unary operator
    // + <expr> | - <expr> | ! <expr> | ~ <expr>

    // the lexer explains what is wrong (unterminated string, invalid escape)
    if (token().type() == tok_incorrect && !token().identifier().empty()) {
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", token().identifier());
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    ParsingError& error = parser_kwerror(  //
        LOC,                               //
        "SyntaxError",                     //
        // fmtstr("Could not deduce the expression {}", str(TokenType(token().type())))  //
        "Expected an expression"  //
    );
    add_wip_expr(error, parent);
    PARSER_THROW(SyntaxError, error);
}

ExprNode* Parser::parse_expression_1(
    Node* parent, ExprNode* primary, int min_precedence, int depth, bool comma) {
    //
    switch (token().type()) {
    case tok_parens: {
        return parse_call(parent, primary, depth);
        break;
    }

    // <expr>.<identifier>
    case tok_dot: {
        return parse_attribute(parent, primary, depth);
    }

    // <expr> := <expr>
    // assign expression instead of the usual assign statement
    case tok_walrus:
        if (!fstring_fields.empty() && _lex.nesting() == fstring_fields.back()) {
            return nullptr;  // f"{x:=^10}": format spec
        }
        return parse_named_expr(parent, primary, depth);

    // <expr> boolop <expr>
    /*
    case tok_boolop:
        return parse_bool_operator(parent, primary, depth);
    case tok_binaryop:
        return parse_binary_operator(parent, primary, depth);
    case tok_compareop:
        return parse_compare_operator(parent, primary, depth);
    */
    case tok_unaryop: return parse_suffix_unary(parent, primary, depth);

    case tok_if: return parse_ifexp(parent, primary, depth);
    case tok_in:
    case tok_operator: {
        // unary only operators (`~`, `!`) cannot follow an operand:
        // the expression ends here (f"{a!r}") or the caller reports the error
        if (!is_binary_operator_family(get_operator_config(token()))) {
            return nullptr;
        }
        return parse_operators(parent, primary, min_precedence, depth);
    }

    // <expr>[
    case tok_square: return parse_subscript(parent, primary, depth);

    // this causes more issues than it solves
    // to allow unpacking we will need to move this to somewhere more specific
    case tok_comma: {
        // If we are going deeper we neeed the user to use ( explicitly
        if (comma) {
            next_token();

            auto expr = parse_literal<TupleExpr>(this, parent, primary, '\0', depth);
            return expr;
        }
        // do not fall through to the slice case
        return nullptr;
    }

    // ':' is only valid inside a subscript
    case ':': {
        if (allow_slice())
            return parse_slice(parent, primary, depth);
    }
    }

    return nullptr;
}

static bool is_string_token(Token const& tok) {
    switch (tok.type()) {
    case tok_string:
    case tok_docstring:
    case tok_formatstr:
    case tok_fstring: return true;
    }
    return false;
}

ExprNode* Parser::parse_string_atom(Node* parent, int depth) {
    switch (token().type()) {
    case tok_formatstr: return parse_special_string(parent, depth);
    case tok_fstring: return parse_joined_string(parent, depth);
    default: return parse_constant(parent, depth);
    }
}

// Implicit concatenation: "a" "b" is "ab", b"a" b"b" is b"ab", "a" f"{b}" is f"a{b}".
// Only string literals: a single Constant, the literals as written are kept in its `source`.
// With an f-string: a JoinedStr, `parts` records where each literal starts so it is printed
// back as written
ExprNode* Parser::parse_strings(Node* parent, int depth) {
    TRACE_START();

    ExprNode* first = parse_string_atom(parent, depth);
    if (!is_string_token(token())) {
        return first;
    }

    Array<ExprNode*> atoms = {first};
    while (is_string_token(token())) {
        atoms.push_back(parse_string_atom(parent, depth));
    }

    bool has_bytes   = false;
    bool has_str     = false;
    bool has_fstring = false;

    for (ExprNode* atom: atoms) {
        if (Constant* cst = cast<Constant>(atom)) {
            bool bytes = cst->value.is_type<Bytes>();
            has_bytes  = has_bytes || bytes;
            has_str    = has_str || !bytes;
        } else {
            has_fstring = true;
            has_str     = true;
        }
    }

    if (has_bytes && has_str) {
        ParsingError& error =
            parser_kwerror(LOC, "SyntaxError", "cannot mix bytes and nonbytes literals");
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    ExprNode* last = atoms[atoms.size() - 1];

    if (!has_fstring) {
        Constant* result = cast<Constant>(first);
        String    data;
        String    source;

        for (ExprNode* atom: atoms) {
            Constant* cst = cast<Constant>(atom);
            data += has_bytes ? cst->value.as<Bytes>().data : cst->value.as<String>();
            if (!source.empty()) {
                source += " ";
            }
            source += cst->source;
        }

        result->set_value(has_bytes ? make_bytes(data) : make_value<String>(data));
        result->source         = source;
        result->end_lineno     = last->end_lineno;
        result->end_col_offset = last->end_col_offset;

        for (std::size_t i = 1; i < atoms.size(); i++) {
            parent->remove_child(atoms[i], true);
            // the literal is freed: it is not a node of the module any more, but it took an id
            dropped_nodes_count++;
        }
        return result;
    }

    JoinedStr* joined = parent->new_object<JoinedStr>();
    joined->lineno         = first->lineno;
    joined->col_offset     = first->col_offset;
    joined->end_lineno     = last->end_lineno;
    joined->end_col_offset = last->end_col_offset;

    for (ExprNode* atom: atoms) {
        JoinedStr::Part part;
        part.start = int(joined->values.size());

        if (JoinedStr* fstr = cast<JoinedStr>(atom)) {
            part.fstring = true;
            part.prefix  = fstr->prefix;
            part.quote   = fstr->quote;
            for (ExprNode* value: fstr->values) {
                value->move(joined);
                joined->values.push_back(value);
            }
            fstr->values.clear();
            parent->remove_child(atom, true);
            // the f-string node is freed, its values moved into the JoinedStr: not a node of
            // the module any more, but it took an id
            dropped_nodes_count++;
        } else {
            atom->move(joined);
            joined->values.push_back(atom);
        }
        joined->parts.push_back(part);
    }

    // the prefix and quote of the first f-string, for passes that ignore `parts`
    for (JoinedStr::Part const& part: joined->parts) {
        if (part.fstring) {
            joined->prefix = part.prefix;
            joined->quote  = part.quote;
            break;
        }
    }
    return joined;
}

ExprNode* Parser::parse_special_string(Node* parent, int depth) {
    TRACE_START();

    // f, r, b, u, rb, br, fr, rf (any case)
    String const& prefix = token().identifier();

    bool fstring = false;
    for (char c: prefix) {
        fstring = fstring || c == 'f' || c == 'F';
    }

    if (fstring) {
        return parse_joined_string(parent, depth);
    }

    // r"", b"", rb"", u"": the lexer decoded the literal according to the prefix
    String prefix_text = prefix;
    bool   bytes       = false;
    for (char c: prefix) {
        bytes = bytes || c == 'b' || c == 'B';
    }

    next_token();

    if (token().type() != tok_string && token().type() != tok_docstring) {
        // the lexer explains what is wrong (unterminated string, invalid escape)
        String message = token().type() == tok_incorrect && !token().identifier().empty()
                             ? token().identifier()
                             : String("Expected a string literal after the prefix");
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", message);
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    }

    String source  = prefix_text + token().source();
    String decoded = token().identifier();

    ExprNode* expr = parse_constant(parent, depth);
    if (Constant* cst = cast<Constant>(expr)) {
        if (bytes) {
            cst->set_value(make_bytes(decoded));
        }
        cst->source = source;
        if (prefix_text == "u" || prefix_text == "U") {
            cst->kind = String("u");
        }
    }
    return expr;
}

struct SetLexerMode {
    SetLexerMode(AbstractLexer& lexer, LexerMode mode): lexer(lexer) {
        old_mode = int(lexer.get_mode());
        lexer.set_mode(int(mode));
    }

    ~SetLexerMode() { lexer.set_mode(old_mode); }

    int            old_mode;
    AbstractLexer& lexer;
};

// The literal parts of the f-string are read one character at a time,
// the values `{...}` are parsed with the regular lexer.
// Constants hold the decoded text: escapes are processed and `{{` `}}` are single braces,
// their `source` keeps the text as written
ExprNode* Parser::parse_joined_string(Node* parent, int depth) {
    Token tok = token();  // `f`

    bool raw = false;
    for (char c: tok.identifier()) {
        raw = raw || c == 'r' || c == 'R';
    }

    JoinedStr* expr = parent->new_object<JoinedStr>();
    expr->prefix    = tok.identifier();
    start_code_loc(expr, token());
    int8 endquote;
    bool triple = false;

    auto fstring_error = [&](String const& message) {
        ParsingError& error = parser_kwerror(LOC, "SyntaxError", message);
        add_wip_expr(error, parent);
        PARSER_THROW(SyntaxError, error);
    };

    // f"{f"{f"{...}"}"}": python's MAXFSTRINGLEVEL, 150 nested f-strings
    struct DepthGuard {
        int& depth;
        DepthGuard(int& depth): depth(depth) { depth += 1; }
        ~DepthGuard() { depth -= 1; }
    } guard(fstring_depth);

    if (fstring_depth >= max_fstring_depth) {
        fstring_error("too many nested f-strings");
    }

    {
        SetLexerMode _(_lex, LexerMode::Character);
        tok      = next_token();  // Quote
        endquote = token().type();

        if (endquote != '"' && endquote != '\'') {
            fstring_error("Expected a string literal after the prefix");
        }

        String quote(1, char(endquote));
        bool   empty = false;

        if (_lex.peekc() == endquote) {
            tok = next_token();  // second quote
            if (_lex.peekc() == endquote) {
                tok    = next_token();  // third quote: f"""..."""
                triple = true;
                quote  = String(3, char(endquote));
            } else {
                // f"": the current token is the closing quote
                empty = true;
            }
        }
        expr->quote = quote;

        String buffer;  // as written, but `{{` `}}` are single braces
        String source;  // as written

        auto pushbuffer = [&]() {
            if (!buffer.empty()) {
                String value = buffer;
                String error = utf8_error(buffer);
                if (!error.empty()) {
                    fstring_error(error);
                }
                if (!raw && !unescape_string(buffer, value, error)) {
                    fstring_error(error);
                }
                Constant* cst = expr->new_object<Constant>(value);
                cst->source   = source;
                expr->values.push_back(cst);
            }
            buffer.clear();
            source.clear();
        };

        auto push = [&](char c) {
            buffer.push_back(c);
            source.push_back(c);
        };

        if (!empty) {
            tok = next_token();
        }

        while (!empty) {
            if (tok.type() == endquote) {
                if (!triple) {
                    break;
                }
                // a single or double quote inside a triple quoted f-string
                int count = 1;
                while (count < 3 && _lex.peekc() == endquote) {
                    tok = next_token();
                    count += 1;
                }
                if (count == 3) {
                    break;
                }
                for (int i = 0; i < count; i++) {
                    push(char(endquote));
                }
                tok = next_token();
                continue;
            }

            if (tok.type() == tok_eof || (tok.type() == '\n' && !triple)) {
                fstring_error(triple ? "unterminated triple-quoted f-string literal"
                                     : "unterminated f-string literal");
                break;
            }

            // keep the escape as is, it is decoded with the rest of the literal
            if (tok.type() == '\\') {
                push('\\');
                tok = next_token();
                if (tok.type() == tok_eof) {
                    continue;
                }
                push(char(tok.type()));
                tok = next_token();
                continue;
            }

            if (tok.type() == '{') {
                char c = _lex.peekc();
                if (c == '{') {
                    buffer.push_back('{');
                    source += "{{";

                    tok = next_token();
                    tok = next_token();
                    continue;
                }

                pushbuffer();
                // Parse FormattedValue
                ExprNode* value = parse_formatted_value_string(expr, depth + 1);

                // f"{x=}": the text `x=` is part of the string, like python
                FormattedValue* formatted = cast<FormattedValue>(value);
                if (formatted != nullptr && !formatted->debug_text.empty()) {
                    expr->values.push_back(expr->new_object<Constant>(formatted->debug_text));
                }
                expr->values.push_back(value);
                tok = token();
                continue;
            }

            if (tok.type() == '}') {
                char c = _lex.peekc();
                if (c != '}') {
                    fstring_error("f-string: single '}' is not allowed");
                }
                buffer.push_back('}');
                source += "}}";
                tok = next_token();
                tok = next_token();
                continue;
            }

            push(char(tok.type()));
            tok = next_token();
        }
        pushbuffer();
    }

    end_code_loc(expr, token());
    expect_token(endquote, true, expr, LOC);
    return expr;
}

ExprNode* Parser::parse_formatted_value_string(Node* parent, int depth) {
    // {<value>(=)?(!<conversion>)?(:<formatspec>)?}
    TRACE_START();

    FormattedValue* expr = parent->new_object<FormattedValue>();
    expr->format_spec    = nullptr;  // not initialized by the node
    start_code_loc(expr, token());

    // newlines are allowed inside the replacement field f"{\n x \n}"
    int32 nesting = _lex.nesting();

    // restore the lexer and parser state even when a SyntaxError is thrown
    struct FieldGuard {
        Parser& parser;
        int32   nesting;
        size_t  fields;
        ~FieldGuard() {
            parser._lex.set_nesting(nesting);
            parser.fstring_fields.resize(fields);
        }
    } guard{*this, nesting, fstring_fields.size()};

    {
        SetLexerMode _(_lex, LexerMode::Default);
        _lex.set_nesting(nesting + 1);
        fstring_fields.push_back(nesting + 1);

        // record the text of the expression for f"{x = }"
        _lex.start_capture();
        expect_token('{', true, expr, LOC);
        expr->value = parse_expression(expr, depth + 1);

        // self documenting expression: f"{x=}" f"{x = !r}" f"{x=:>10}"
        if (token().type() == tok_assign) {
            next_token();  // `!`, `:` or `}`, the whitespace after `=` was read

            // drop the token that ends the text
            String      text = _lex.stop_capture();
            std::size_t end  = token().text_size();
            if (end == 0) {
                end = 1;
            }
            expr->debug_text = text.substr(0, text.size() >= end ? text.size() - end : 0);
        } else {
            _lex.stop_capture();
        }

        // conversion: !r !s !a
        if (is_operator(token(), "!")) {
            Token conv = next_token();
            String name = conv.identifier();

            if (conv.type() == tok_identifier && name == "r") {
                expr->conversion = ConversionKind::Representation;
            } else if (conv.type() == tok_identifier && name == "s") {
                expr->conversion = ConversionKind::String;
            } else if (conv.type() == tok_identifier && name == "a") {
                expr->conversion = ConversionKind::ASCII;
            } else {
                ParsingError& error = parser_kwerror(
                    LOC, "SyntaxError", "f-string: invalid conversion character: expected 's', 'r', or 'a'");
                add_wip_expr(error, parent);
                PARSER_THROW(SyntaxError, error);
            }
            next_token();  // `:` or `}`
        } else if (!expr->debug_text.empty() && token().type() != ':' &&
                   token().type() != tok_walrus) {
            // f"{x=}" is f"x={x!r}"
            expr->conversion          = ConversionKind::Representation;
            expr->implicit_conversion = true;
        }
    }

    fstring_fields.resize(guard.fields);

    if (token().type() == ':') {
        next_token();  // eat ':' so we get next character
        expr->format_spec = parse_format_spec(expr, depth);
    } else if (token().type() == tok_walrus) {
        // f"{x:=^10}": `=` fill character
        next_token();
        expr->format_spec = parse_format_spec(expr, depth, "=");
    }

    // the closing `}` was read in character mode (format spec) or decremented the nesting
    _lex.set_nesting(nesting);

    end_code_loc(expr, token());
    expect_token('}', true, expr, LOC);

    return expr;
}

JoinedStr* Parser::parse_format_spec(Node* parent, int depth, String const& prefix) {
    // [[fill]align][sign][#][0][minimumwidth][.precision][type]
    // https://peps.python.org/pep-3101/
    TRACE_START();

    // str{<something>}end
    JoinedStr* expr = parent->new_object<JoinedStr>();
    start_code_loc(expr, token());

    String buffer = prefix;

    auto pushbuffer = [&]() {
        if (!buffer.empty()) {
            Constant* cst = expr->new_object<Constant>(buffer);
            cst->source   = buffer;
            expr->values.push_back(cst);
            buffer.clear();
        }
    };

    // Get Current token
    char c     = token().type();
    bool first = true;
    while (c != '}') {

        if (c == '{') {
            pushbuffer();
            {
                SetLexerMode _(_lex, LexerMode::Default);
                if (!first) {
                    next_token();  // token is now {
                }
                expect_token('{', true, expr, LOC);
                expr->values.push_back(parse_expression(expr, depth + 1));
            }

            expect_token('}', true, expr, LOC);
            c     = token().type();
            first = true;
            continue;
        }

        if (!first) {
            c = next_token().type();
        }
        buffer.push_back(c);
        c     = _lex.peekc();
        first = false;
    }

    pushbuffer();

    // Current token becomes '}'
    // (after a nested value `{c:{w}}` the current token is already the closing brace)
    if (token().type() != '}') {
        next_token();
    }

    {
        SetLexerMode _(_lex, LexerMode::Default);
        expect_token('}', false, expr, LOC);
    }
    return expr;
}

Token const& Parser::next_token() {
    // add current token to the line and fetch next one
    COZ_BEGIN("T::Lexer::next_token");

    // desindent are issued right after newlines
    int8 type     = token().type();
    is_empty_line = type == tok_newline || type == tok_desindent || type == tok_indent;

    Token const& current = token();
    currentline.add(current);
    switch (current.type()) {
    case tok_newline:
    case tok_indent:
    case tok_desindent:
    case tok_comment:
    case tok_eof: break;
    default: _last_token.reset(current.type(), current.line(), current.end_col());
    }
    Token const& tok = _lex.next_token();

    COZ_PROGRESS_NAMED("Lexer::next_token");
    COZ_END("T::Lexer::next_token");
    return tok;
}

}  // namespace lython
