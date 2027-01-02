#ifndef LYTHON_PARSER_H
#define LYTHON_PARSER_H

#include "utilities/recursion.h"
#include "ast/nodes.h"
#include "dependencies/coz_wrap.h"
#include "lexer/lexer.h"
#include "logging/logging.h"
#include "mode.h"
#include "parser/parsing_error.h"
#include "utilities/metadata.h"
#include "utilities/printing.h"

#include <iostream>
#include <numeric>
#include <unordered_map>

namespace lython {

enum class ParsingContext
{
    None,
    Comprehension,
    Slice,
};

/* Saves all the token that makes up for the current line
 * this is used for printing better error message
 */
// The tokens of the current line (the error messages print them): the slots of the previous
// lines are reused, their strings keep their buffers
struct TokenBuffer {

    void add(Token const& tok) {
        if (tok.type() == tok_newline) {
            count = 0;
        } else if (count < tokens.size()) {
            tokens[count++] = tok;
        } else {
            tokens.push_back(tok);
            count = tokens.size();
        }
    }

    bool         empty() const { return count == 0; }
    Token const& back() const { return tokens[count - 1]; }
    Array<Token> line() const { return Array<Token>(tokens.begin(), tokens.begin() + count); }

    private:
    Array<Token> tokens;
    std::size_t  count = 0;
};

/**
 * The parser is responsible for transforming the source code into the AST.
 * notifying the users of any syntax error that could prevent it from completing
 * the transformation.
 *
 * SyntaxError will exclusively come from this object.
 *
 * The parser is an handwritten recursive decent parser. It uses the next token
 * to decide which AST-node it should parse next.
 * In case of an error (i.e unexpected token) the parser continues as if was token
 * was defined. This can cause cascading SyntaxError, users should focus on the first one.
 *
 */
class Parser {
    public:
    Parser(AbstractLexer& lexer): _lex(lexer) { metadata_init_names(); }

    Logger& parsinglog = lython::outlog();

    // the dial of the analysis (src/mode.h, docs/mode.rst): the mode, the features and the code
    // overrides the caller resolved (the command line, the pyproject.toml of the project, the
    // extension of the file). Public and set before the parse; the parser reads the `# lython:`
    // pragma of the file into it (Parser::read_pragma). The features themselves are read by the
    // parser and by sema in the follow up tickets of the epic
    AnalysisOptions options;

    ParsingError&
    parser_kwerror(lython::CodeLocation const& loc, String const& exception, String const& msg) {
        current_error += 1;
        lyassert(current_error == errors.size(), "Only one error at a time can happen");

        auto& details          = errors.emplace_back(ParsingError());
        details.error_kind     = exception;
        details.message        = msg;
        details.loc            = loc;
        details.received_token = token();

        parsinglog.log(lython::LogLevel::Error, loc, "{}: {}", exception, msg);
        return details;
    }

    bool has_errors() const { return errors.size() > 0; }

    // the statements the parser read before the parse of the module started: the leading
    // comments of the file, the ones the `# lython:` pragma of the file is read from
    // (Parser::leading_comments). They are the statements at the head of the body
    Array<StmtNode*> module_leading_comments;

    void parse_to_module(Module* module) {
        // lookup the module

        try {
            parse_body(module, module->body, 0);
        } catch (ParsingException const&) {
            // this is SyntaxError: Expected a body
            // it was inserted by parse_body
            // and raised to reach the parent block
            // this is the top level block no need to go further up
        }
    }

    // Stream API
    StmtNode* next(Module* module) {
        StmtNode* stmt = parse_one(module, 0);
        module->body.push_back(stmt);
        return stmt;
    }

    // the module is named after the file it is read from: `a/b.py` is `a.b`, `a/__init__.py` is
    // the package `a` (Module::name / Module::package, the relative imports and `__name__`)
    Module* parse_module();

    Token  parse_body(Node* parent, Array<StmtNode*>& out, int depth);
    Token  parse_except_handler(Try* parent, Array<ExceptHandler>& out, int depth);
    void   parse_alias(Node* parent, Array<Alias>& out, int depth, Array<int>* lines = nullptr);
    Token  parse_match_case(Node* parent, Array<MatchCase>& out, int depth);
    String parse_module_path(Node* parent, int& level, int depth);

    // Patterns
    Pattern* parse_match_sequence(Node* parent, int depth);
    Pattern* parse_match_star(Node* parent, int depth);
    Pattern* parse_match_mapping(Node* parent, int depth);

    Pattern* parse_match_group_or_sequence(Node* parent, int depth);
    Pattern* parse_match_or(Node* parent, Pattern* primary, int depth);
    Pattern* parse_match_as_or_class(Node* parent, int depth);
    Pattern* parse_match_as(Node* parent, int depth);
    Pattern* parse_match_as(Node* parent, Pattern* primary, int depth);
    Pattern* parse_match_class(Node* parent, int depth);
    Pattern* parse_match_class(Node* parent, ExprNode* cls, int depth);

    // Pattern Dispatch
    Pattern* parse_case_patterns(Node* parent, int depth);      // top level of a case (open sequence)
    Pattern* parse_pattern(Node* parent, int depth);            // or_pattern ['as' NAME]
    Pattern* parse_pattern_1(Node* parent, int depth);          // closed pattern
    Pattern* parse_maybe_star_pattern(Node* parent, int depth); // '*' NAME | pattern

    StmtNode* parse_one(Node* parent, int depth, bool interactive = false);

    // Statement_1
    StmtNode* parse_function_def(Node* parent, bool async, int depth);
    StmtNode* parse_class_def(Node* parent, int depth);
    StmtNode* parse_for(Node* parent, int depth, bool is_async = false);
    StmtNode* parse_while(Node* parent, int depth);
    StmtNode* parse_if(Node* parent, int depth);
    StmtNode* parse_if_alt(Node* parent, int depth);
    StmtNode* parse_match(Node* parent, int depth);
    StmtNode* parse_with(Node* parent, int depth, bool is_async = false);
    StmtNode* parse_raise(Node* parent, int depth);
    StmtNode* parse_try(Node* parent, int depth);
    StmtNode* parse_assert(Node* parent, int depth);
    StmtNode* parse_import(Node* parent, int depth);
    StmtNode* parse_import_from(Node* parent, int depth);
    StmtNode* parse_global(Node* parent, int depth);
    StmtNode* parse_nonlocal(Node* parent, int depth);
    StmtNode* parse_typealias(Node* parent, int depth);
    void      parse_type_params(Node* stmt, Array<TypeParam>& type_params, int depth);
    void      generic_definition_error(Node* stmt, Array<ExprNode*> const& exprs);
    StmtNode* parse_return(Node* parent, int depth);
    StmtNode* parse_del(Node* parent, int depth);
    StmtNode* parse_pass(Node* parent, int depth);
    StmtNode* parse_break(Node* parent, int depth);
    StmtNode* parse_continue(Node* parent, int depth);
    StmtNode* parse_comment_stmt(Node* parent, int depth);

    // Statement_2
    StmtNode* parse_assign(Node* parent, ExprNode* epxr, int depth);
    StmtNode* parse_augassign(Node* parent, ExprNode* epxr, int depth);
    StmtNode* parse_annassign(Node* parent, ExprNode* epxr, int depth);

    // Statement Dispatch
    // ------------------
    StmtNode* parse_statement(Node* parent, int depth);
    StmtNode* parse_statement_primary(Node* parent, int depth);

    // Primary expression
    // parse_expression_1
    Comment*  parse_comment(Node* parent, int depth);
    ExprNode* parse_await(Node* parent, int depth);
    StmtNode* parse_yield_stmt(Node* parent, int depth);
    ExprNode* parse_yield(Node* parent, int depth);
    ExprNode* parse_yield_from(Node* parent, int depth);
    ExprNode* parse_name(Node* parent, int depth);
    ExprNode* parse_lambda(Node* parent, int depth);
    ExprNode* parse_constant(Node* parent, int depth);
    ExprNode* parse_ifexp_ext(Node* parent, int depth);

    ExprNode*  parse_special_string(Node* parent, int depth);
    ExprNode*  parse_strings(Node* parent, int depth);
    void       adopt_target(StmtNode* stmt, ExprNode* target);

    Optional<Docstring> extract_docstring(Array<StmtNode*>& body);
    // the pragma of one comment line: the key and its value, false when the line is not one
    static bool pragma_line(String const& text, String& key, String& value);
    // the pragma of a text (the comment lines of a module, its docstring): the mode it names,
    // false when it names none or an unknown one
    static bool pragma_mode(String const& text, ::lython::Mode& mode);
    // the pragma of the module: the comments of its body and the ones the parser held for the
    // statements that follow (parse_module read the leading ones before the parse)
    void read_pragma(Module* module);
    // the comment lines at the beginning of the module (the pragma of the file)
    String leading_comments();  // public: the tests read it
    ExprNode*  parse_string_atom(Node* parent, int depth);
    ExprNode*  parse_joined_string(Node* parent, int depth);
    ExprNode*  parse_formatted_value_string(Node* parent, int depth);
    // `prefix`: the start of the spec already read, f"{x:=^10}" is lexed as `x` `:=` `^10`
    JoinedStr* parse_format_spec(Node* parent, int depth, String const& prefix = String());

    ExprNode* parse_starred(Node* parent, int depth);
    ExprNode* parse_list(Node* parent, int depth);
    ExprNode* parse_tuple_generator(Node* parent, int depth);
    ExprNode* parse_set_dict(Node* parent, int depth);
    ExprNode* parse_prefix_unary(Node* parent, int depth);

    void      parse_comprehension(Node* parent, Array<Comprehension>& out, char kind, int depth);
    Arguments parse_arguments(Node* parent, char kind, int depth);
    // `comments`: the comments inside the parentheses (Call::comments, ClassDef::comments)
    Token parse_call_args(Node*             parent,
                          Array<ExprNode*>& args,
                          Array<Keyword>&   keywords,
                          int               depth,
                          Array<Comment*>*  comments = nullptr);
    void parse_withitem(Node* parent, Array<WithItem>& out, int depth);
    ExprNode* parse_star_targets(Node* parent, int depth);

    // parse_expression_2
    // TODO: primary has the parent has GC not the expression it belongs to
    ExprNode* parse_named_expr(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_bool_operator(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_binary_operator(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_compare_operator(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_suffix_unary(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_call(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_attribute(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_subscript(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_slice(Node* parent, ExprNode* primary, int depth);
    ExprNode* parse_star_expression(Node* parent, int depth);
    ExprNode* parse_ifexp(Node* parent, ExprNode* primary, int depth);

    // Extension
    ExprNode* parse_xml(Node* parent, int depth);

    // Expression Dispatcher
    // ---------------------
    // using the current token dispatch to the correct parsing routine
    ExprNode* parse_expression(Node* parent, int depth, bool comma = false);

    ExprNode* parse_expression_primary(Node* parent, int depth);

    ExprNode* parse_expression_1(
        Node* parent, ExprNode* primary, int min_precedence, int depth, bool comma = false);

    ExprNode* parse_operators(Node* parent, ExprNode* lhs, int min_precedence, int depth);
    ExprNode* parse_operand(Node* parent, int depth);  // primary + call/attribute/subscript
    void      reject_not_operand(Node* parent, int precedence);
    ExprNode* parse_target(Node* parent, int depth);   // assignment / for target

    // Helpers
    // -------
    void start_code_loc(CommonAttributes* target, Token const& tok);

    void end_code_loc(CommonAttributes* target, Token const& tok);

    // end at the last token consumed (python's end_col_offset)
    void end_code_loc(CommonAttributes* target);

    // the start / end of an expression including its parentheses: `(a + b) * c` starts at `(`
    void start_from(CommonAttributes* target, CommonAttributes const* node);
    void end_from(CommonAttributes* target, CommonAttributes const* node);

    // `(expr)` the parentheses around a node (the node keeps its own location)
    void set_parenthesized(CommonAttributes const* node, Token const& open);

    bool                       is_valid_value();
    Value get_value(Node* parent);

    OpConfig const& get_operator_config(Token const& tok) const;

    bool is_binary_operator_family(OpConfig const& conf);

    // the first line of an element of a bracketed list (its parentheses included)
    int start_line(CommonAttributes const* node) const;

    // the comments read inside the brackets opened on `open_line`, before the current token
    // (the closing bracket) are attached to their container: a comment follows the element
    // starting last on or before its line (`starts`: the first line of each element, in the
    // printed order), -1 when it is before the first one
    void take_bracket_comments(Node*             owner,
                               int               open_line,
                               Array<int> const& starts,
                               Array<Comment*>&  out);

    // the comments inside brackets no container took (`(a +  # c\n b)`) become comment
    // lines: the ones read before the current statement (the header of a compound statement)
    // are pending, they start its body (all of them at the end of the file)
    void flush_bracket_comments(Node* parent, int col, bool all);
    // the ones of the statement just parsed: comment lines before it
    void statement_bracket_comments(Node* parent, int col, Array<StmtNode*>& out);

    void add_inline_comment(StmtNode* stmt, int depth) {
        //
        add_inline_comment(stmt, stmt, depth);
    }

    template <typename T>
    void add_inline_comment(Node* parent, T* stmt, int depth) {
        if (token().type() == tok_comment) {
            stmt->comment = parse_comment(parent, depth + 1);
        }
    }

    // Error Handling
    // --------------
    void expect_token(int expected, bool eat, Node* wip_expression, CodeLocation const& loc);

    void expect_operator(String const& op, bool eat, Node* wip_expression, CodeLocation const& loc);

    // eats the indent token starting the block of a compound statement
    // `what` names the statement for the IndentationError: "'if' statement", "function definition"
    void expect_block(String const& what, int line, Node* wip_expression, CodeLocation const& loc);

    // a body made of simple statements on the same line as the `:` (`if x: a = 1; b = 2`)
    // returns false (nothing is consumed) when the body is an indented block,
    // `last` is set to the last token of the body
    bool parse_inline_body(Node* parent, Array<StmtNode*>& out, Token& last, int depth);

    void expect_tokens(Array<int> const&   expected,
                       bool                eat,
                       Node*               wip_expression,
                       CodeLocation const& loc);

    // check for a new lines and eats all the subsequent newlines
    // NB: maybe we should each repeating newlines inside the lexer
    // NB: making the lexer not eat new line enable the lexer to be closer
    // to the original code when it is used for formatting only
    void expect_newline(Node* wip_expression, CodeLocation const& loc);

    void expect_comment_or_newline(StmtNode* stmt, int depth, CodeLocation const& loc);

    void error_recovery(ParsingError* error);

    void ensure_valid();

    void show_diagnostics(std::ostream& out);

    // Shortcuts
    // ---------
    Token const& next_token();
    Token const& token() const { return _lex.token(); }
    Token const& peek_token() const { return _lex.peek_token(); }

    String get_identifier() const {
        if (token().type() == tok_identifier) {
            return token().identifier();
        }
        return String("<identifier>");
    }

    bool async() const {
        if (async_mode.size() <= 0) {
            return false;
        }

        return async_mode[int(async_mode.size()) - 1];
    }

    // not 100% sure this is the right way
    ExprContext context() const {
        if (_context.size() <= 0) {
            return ExprContext::Load;
        }

        return _context[int(_context.size()) - 1];
    }

    ParsingContext parsing_ctx() const {
        int n = int(parsing_context.size());
        if (n == 0)
            return ParsingContext::None;

        return parsing_context[n - 1];
    }

    bool is_tok_statement_ender() const;

    // `match` and `case` are soft keywords: names, unless `match` starts a match statement
    bool is_soft_keyword(char const* name) const;
    bool is_match_statement();
    // the end of a simple statement: a statement ender or the `;` before the next statement
    bool is_tok_simple_statement_ender() const;
    void expect_simple_statement_end(Node* stmt, CodeLocation const& loc);

    bool allow_slice() const { return parsing_ctx() == ParsingContext::Slice; }

    Array<ParsingError> const& get_errors() const { return errors; }

    // the nodes the parser made and dropped while parsing the module it just parsed: the
    // literals of an implicit concatenation are merged into one node and the ones it does not
    // keep are freed (Parser::parse_strings). They took an id of the module and are not in its
    // tree, so the ids of the nodes of a module are 1 .. <nodes> + dropped_nodes().
    int dropped_nodes() const { return dropped_nodes_count; }

    // the diagnostics of the parsing errors (in source order): the code of the error kind, the
    // message, the range of the token that was received
    Array<Diagnostic> diagnostics();

    // the diagnostics of the parsing errors the options of the parser keep (src/diagnostics.h):
    // a code the mode of the analysis drops is not reported. `diagnostics()` gives them all, the
    // consumers that want the whole set (the language server, the tests of the codes) use it
    Array<Diagnostic> filtered_diagnostics();

    // the diagnostic of a parsing error: its code, its message, the range of the token it
    // received (the one of the node it was parsing otherwise), the file of the lexer
    Diagnostic diagnostic(ParsingError const& error);

    enum class Mode
    {
        Stmt,
        Expr,
        Pattern
    };

    private:
    Token       previous = dummy();
    TokenBuffer currentline;

    public:
    int expression_depth = 0;  // nested parse_expression_primary
    int nesting_depth    = 0;  // nested parse_expression / parse_operators
    int fstring_depth    = 0;  // nested f-strings

    // python's limits: the depth of its parser stack (MAXSTACK), the nesting of the
    // f-strings (MAXFSTRINGLEVEL)
    // (less in WebAssembly, see max_ast_depth)
    static constexpr int max_expression_depth = max_ast_depth < 6000 ? max_ast_depth : 6000;
    static constexpr int max_fstring_depth    = 150;

    // lexer nesting inside the replacement fields of the f-strings being parsed:
    // a `:=` at that level starts the format spec f"{x:=^10}", it is not a walrus
    Array<int32> fstring_fields;

    void clear_errors() { errors.clear(); }

    private:
    Array<StmtNode*>      _pending_comments;
    int                   _block_indent = -1;  // column of the indent read by expect_block
    // last token consumed (not a newline / indent): its kind and position, not its text (a copy
    // of the token per token is slow in a -O0 build), a keyword knows its size
    Token                 _last_token;

    struct Extent {
        int lineno, col_offset, end_lineno, end_col_offset;
    };
    std::unordered_map<CommonAttributes const*, Extent> _parens;
    // indent tokens of unexpected indents, their desindent tokens do not close the block
    int                   _unexpected_indents = 0;
    bool                  with_extension = true;
    Array<ExprContext>    _context;
    Array<bool>           async_mode;
    Array<FunctionDef*>   function_stack;  // functions being parsed, a yield makes them generators
    Array<ParsingContext> parsing_context;
    AbstractLexer&        _lex;

    bool                is_empty_line = true;
    int                 current_error = -1;
    int                 dropped_nodes_count = 0;
    Array<ParsingError> errors;
};

}  // namespace lython
#endif
