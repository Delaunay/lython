#include "lexer/literals.h"
#include "utilities/printing.h"

#include "ast/nodes.h"
#include "ast/visitor.h"
#include "dependencies/fmt.h"
#include "lexer/unlex.h"
#include "logging/logging.h"
#include "parser/parsing_error.h"
#include "utilities/allocator.h"
#include "utilities/strings.h"

#include "dependencies/formatter.h"

namespace lython {

// Docstrings hold the decoded value, real newlines are fine between triple quotes
static String docstring_literal(Docstring const& doc) {
    if (!doc.source.empty()) {
        return doc.source;
    }
    String const& value = doc.docstring;
    String        body;
    for (char c: value) {
        if (c == '\\' || c == '"') {
            body.push_back('\\');
        }
        body.push_back(c);
    }
    return "\"\"\"" + body + "\"\"\"";
}


struct PrintTrait {
    using Trace   = std::false_type;
    using StmtRet = bool;
    using ExprRet = bool;
    using ModRet  = bool;
    using PatRet  = bool;

    enum
    { MaxRecursionDepth = LY_MAX_VISITOR_RECURSION_DEPTH };
};

int  get_precedence(Node const* node);

std::ostream& operator<<(std::ostream& out, Comprehension const& self);

void print_op(std::ostream& out, UnaryOperator op);
void print_op(std::ostream& out, CmpOperator op);
void print_op(std::ostream& out, BinaryOperator op, bool aug);
void print_op(std::ostream& out, BoolOperator op);

#define ReturnType bool

struct PrinterConfig {
    //
    int max_line;
};

struct PrinterContext {
    //
};

// the suffixes of a chain as the printer sees them (it only reads the tree)
using ChainSuffix = ExprNode const* (*)(Node const*, ExprNode const*);

// Change this to return strings so we can change the format of partial results

struct Printer: BaseVisitor<Printer, true, PrintTrait, std::ostream&, int> {
    using Super = BaseVisitor<Printer, true, PrintTrait, std::ostream&, int>;

    PrinterContext context;
    String         l0;

    // the string literals as python's repr() writes them (unparse(): the annotations of
    // `from __future__ import annotations`)
    bool python_strings = false;

    // yield, yield from and := print their own parentheses unless they are the node
    // printed where python accepts them bare (`x = yield`, `f(x := 1)`)
    Node const* bare = nullptr;

    enum class Bare
    {
        Yield,
        NamedExpr
    };

    void exec_bare(ExprNode const* node, int depth, std::ostream& out, int level, Bare kind) {
        bool ok = false;
        if (node != nullptr) {
            if (kind == Bare::Yield) {
                ok = node->kind == NodeKind::Yield || node->kind == NodeKind::YieldFrom;
            } else {
                ok = node->kind == NodeKind::NamedExpr;
            }
        }
        Node const* prev = bare;
        bare             = ok ? node : nullptr;
        exec(node, depth, out, level);
        bare = prev;
    }

    // parenthesized unless printed bare
    template <typename Fun>
    void self_parens(Node const* self, std::ostream& out, Fun fun) {
        bool parens = bare != self;
        bare        = nullptr;
        if (parens) {
            out << '(';
        }
        fun();
        if (parens) {
            out << ')';
        }
    }

    String         latest = String(128, ' ');

    String const indent(int level, int scale = 4) {
        if (level <= 0)
            return l0;

        // one time allocation of an empty string
        latest.resize(std::size_t(scale * level), ' ');
        return latest;
    }

    void maybe_inline_comment(
        Comment* com, int depth, std::ostream& out, int level, CodeLocation const& loc) {
        if (com != nullptr) {
            // lython::log(lython::LogLevel::Info, loc, "printing inline comment {}", com->comment);
            out << "  ";  // PEP 8: two spaces before an inline comment
            exec(com, depth, out, level);
        }
    }

    StringStream fmt(ExprNode const* node, int depth, int level) {
        StringStream ss;
        exec(node, depth, ss, level);
        return ss;
    }

    static bool is_definition(StmtNode const* stmt) {
        return stmt != nullptr && (stmt->kind == NodeKind::FunctionDef || stmt->kind == NodeKind::ClassDef);
    }

    // a comment line is an expression statement holding a Comment
    static bool is_comment(StmtNode const* stmt) {
        Expr const* expr = stmt != nullptr ? cast<Expr>(stmt) : nullptr;
        return expr != nullptr && expr->value != nullptr && expr->value->kind == NodeKind::Comment;
    }

    // the statement at `i` starts a definition: a def / class or the comments right before one
    static bool starts_definition(Array<StmtNode*> const& body, std::size_t i) {
        while (i < body.size() && is_comment(body[i])) {
            i += 1;
        }
        return i < body.size() && is_definition(body[i]);
    }

    // PEP 8 blank lines: two around the top level functions and classes, one around the
    // nested ones (methods); the comments before a definition stay with it.
    // `after_docstring`: the body follows the docstring of its function or class
    ReturnType print_body(Array<StmtNode*> const& body,
                          int                     depth,
                          std::ostream&           out,
                          int                     level,
                          bool                    after_docstring = false) {
        int const       blank_lines = level <= 0 ? 2 : 1;
        bool            has_prev    = after_docstring;
        StmtNode const* prev        = nullptr;

        for (std::size_t i = 0; i < body.size(); i++) {
            StmtNode const* stmt = body[i];
            if (stmt == nullptr) {
                continue;
            }

            if (has_prev) {
                bool after_comment = is_comment(prev);
                if (is_definition(prev) || (!after_comment && starts_definition(body, i))) {
                    out << String(std::size_t(blank_lines), '\n');
                }
            }
            has_prev = true;
            prev     = stmt;

            out << indent(level);
            int saved_level       = stmt_level;
            stmt_level            = level;
            bool printed_new_line = exec(stmt, depth, out, level);
            stmt_level            = saved_level;

            if (stmt->has_inline_comment()) {
                maybe_inline_comment(stmt->comment, depth, out, level, LOC);
            }

            if (!printed_new_line && i + 1 < body.size()) {
                out << "\n";
            }
        }

        return true;
    }

    ReturnType excepthandler(ExceptHandler const& self, int depth, std::ostream& out, int level, bool star = false) {
        out << '\n' << indent(level) << (star ? "except* " : "except ");

        if (self.type.has_value()) {
            exec(self.type.value(), depth, out, level);
        }

        if (self.name.has_value()) {
            out << " as ";
            out << self.name.value();
        }

        out << ":";
        maybe_inline_comment(self.comment, depth, out, level, LOC);
        out << "\n";
        return print_body(self.body, depth, out, level + 1);
    }

    ReturnType matchcase(MatchCase const& self, int depth, std::ostream& out, int level) {
        out << indent(level) << "case ";
        exec(self.pattern, depth, out, level);

        if (self.guard.has_value()) {
            out << " if ";
            exec(self.guard.value(), depth, out, level);
        }

        out << ":";
        maybe_inline_comment(self.comment, depth, out, level, LOC);
        out << "\n";
        return print_body(self.body, depth, out, level + 1);
    }

    // the indentation of the statement being printed and the number of the brackets printed
    // one element per line around the current position
    int stmt_level    = 0;
    int bracket_level = 0;

    // the elements of a bracketed list, `print(i)` prints element `i`. Without comments:
    // `a, b`. With comments (Comment::element): one element per line, each comment after its
    // element, the closing bracket on a line of its own:
    //
    //      f(  # -1
    //          a,  # 0
    //          # 0
    //          b,
    //      )
    //
    // `trailing`: a comma after the last element too (not for `x[a]`, `(a)`)
    template <typename Fun>
    void elements(std::ostream&          out,
                  int                    depth,
                  int                    n,
                  Array<Comment*> const& comments,
                  bool                   trailing,
                  Fun                    print) {
        if (comments.empty()) {
            for (int i = 0; i < n; i++) {
                if (i > 0) {
                    out << ", ";
                }
                print(i);
            }
            return;
        }

        bracket_level += 1;
        int  inner         = stmt_level + bracket_level;
        auto comments_after = [&](int element) {
            bool first = true;
            for (Comment const* com: comments) {
                // a pass changed the elements (sema reorders the arguments)
                int at = std::min(com->element, n - 1);
                if (at != element) {
                    continue;
                }
                if (first && !com->own_line) {
                    out << "  ";
                } else {
                    out << "\n" << indent(inner);
                }
                exec(com, depth, out, 0);
                first = false;
            }
        };

        comments_after(-1);
        for (int i = 0; i < n; i++) {
            out << "\n" << indent(inner);
            print(i);
            if (i + 1 < n || trailing) {
                out << ",";
            }
            comments_after(i);
        }

        bracket_level -= 1;
        out << "\n" << indent(stmt_level + bracket_level);
    }

    void arguments(Arguments const& self, int depth, std::ostream& out, int level);
    void type_params(Array<TypeParam> const& params, int depth, std::ostream& out);
    void withitem(WithItem const& self, int depth, std::ostream& out, int level);
    void alias(Alias const& self, int depth, std::ostream& out, int level);
    void keyword(Keyword const& self, int depth, std::ostream& out, int level);

    void arg(Arg const& self, int depth, std::ostream& out, int level) {
        out << self.arg;

        if (self.annotation.has_value()) {
            out << ": ";
            exec(self.annotation.value(), depth, out, level);
        }
    }
#define FUNCTION_GEN(name, fun) \
    ReturnType fun(const name* node, int depth, std::ostream& out, int level);

    KW_FOREACH_ALL(FUNCTION_GEN)

#undef FUNCTION_GEN
};

void comprehension(Printer& p, Comprehension const& self, int depth, std::ostream& out, int level);

std::ostream& operator<<(std::ostream& out, Comprehension const& self) {
    Printer p;
    comprehension(p, self, 0, out, 0);
    return out;
}

// print a sub expression, with parenthesis if it binds looser than its parent
#define PRINT_OPERAND(expr, parens)       \
    {                                     \
        bool _parens = (parens);          \
        if (_parens) {                    \
            out << '(';                   \
        }                                 \
        exec(expr, depth, out, _parens ? -1 : level); \
        if (_parens) {                    \
            out << ')';                   \
        }                                 \
    }


// The postfix chains (`x.a.b`, `f(1)(2)`, `s[0][1]`, `f(1).a[2]`) are printed by a loop over
// their suffixes: the chain is split (split_chain, ast/nodes.h), its base is printed once and
// each suffix follows it. A chain of thousands of suffixes is as many nested nodes deep but
// python accepts it, the C stack must not be the limit (utilities/recursion.h).
//
// (5).real: `5.real` would lex as the float `5.` followed by a name
ReturnType Printer::attribute(Attribute const* self, int depth, std::ostream& out, int level) {
    ExprNode const* base = self;
    Array<Attribute const*> chain;
    split_chain<Attribute const, ExprNode const*, ChainSuffix, false>(base, chain, [](Attribute const*, ExprNode const*) {
        return (Attribute const*)nullptr;
    });

    if (cast<Constant>(base) != nullptr) {
        StringStream ss;
        exec(base, depth, ss, level);
        String text   = ss.str();
        bool   digits = !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
            return std::isdigit((unsigned char)c) || c == '_';
        });
        if (digits) {
            out << "(" << text << ")";
            for (Attribute const* node: chain) {
                out << "." << node->attr;
            }
            return false;
        }
    }

    bool parens = get_precedence(base) < 1000;
    if (parens) {
        out << '(';
    }
    exec(base, depth, out, parens ? -1 : level);
    if (parens) {
        out << ')';
    }
    for (Attribute const* node: chain) {
        out << "." << node->attr;
    }
    return false;
}

ReturnType Printer::subscript(Subscript const* self, int depth, std::ostream& out, int level) {
    ExprNode const* base = self;
    Array<Subscript const*> chain;
    split_chain<Subscript const, ExprNode const*, ChainSuffix, false>(base, chain, [](Subscript const*, ExprNode const*) {
        return (Subscript const*)nullptr;
    });

    bool parens = get_precedence(base) < 1000;
    if (parens) {
        out << '(';
    }
    exec(base, depth, out, parens ? -1 : level);
    if (parens) {
        out << ')';
    }
    for (Subscript const* node: chain) {
        out << "[";
        // a[1, 2]: the tuple does not need parenthesis
        exec(node->slice, depth, out, -1);
        out << "]";
    }
    return false;
}

ReturnType Printer::call(Call const* self, int depth, std::ostream& out, int level) {
    ExprNode const* base = self;
    Array<Call const*> chain;
    split_chain<Call const, ExprNode const*, ChainSuffix, false>(base, chain, [](Call const*, ExprNode const*) { return (Call const*)nullptr; });

    bool parens = get_precedence(base) < 1000;
    if (parens) {
        out << '(';
    }
    exec(base, depth, out, parens ? -1 : level);
    if (parens) {
        out << ')';
    }
    for (Call const* node: chain) {
        out << "(";
        int nargs    = int(node->args.size());
        int nvarargs = int(node->varargs.size());
        int n        = nargs + nvarargs + int(node->keywords.size());
        elements(out, depth, n, node->comments, true, [&](int i) {
            if (i < nargs) {
                // never top level: f((a, b)), f(x := 1)
                exec_bare(node->args[i], depth, out, 0, Bare::NamedExpr);
                return;
            }
            if (i < nargs + nvarargs) {
                exec_bare(node->varargs[i - nargs], depth, out, 0, Bare::NamedExpr);
                return;
            }

            auto const& key = node->keywords[i - nargs - nvarargs];

            // f(**kwargs) has no name
            if (key.arg) {
                out << key.arg;
                out << "=";
            } else {
                out << "**";
            }

            // f(a=(x := 1)), f(**(x := 1))
            exec(key.value, depth, out, 0);
        });
        out << ")";
    }
    return false;
}

ReturnType Printer::starred(Starred const* self, int depth, std::ostream& out, int level) {
    out << "*";
    // [*a, *b]: the operand of a star is an `|` expression
    PRINT_OPERAND(self->value, get_precedence(self->value) < 7);
    return false;
}

ReturnType Printer::module(Module const* self, int depth, std::ostream& out, int level) {
    return print_body(self->body, depth, out, level);
}

ReturnType Printer::raise(Raise const* self, int depth, std::ostream& out, int level) {
    out << "raise";
    if (self->exc.has_value()) {
        out << " ";
        exec(self->exc.value(), depth, out, level);
    }

    if (self->cause.has_value()) {
        out << " from ";
        exec(self->cause.value(), depth, out, level);
    }
    return false;
}

ReturnType Printer::assertstmt(Assert const* self, int depth, std::ostream& out, int level) {
    out << "assert ";
    exec(self->test, depth, out, level);

    if (self->msg.has_value()) {
        out << ", ";
        exec(self->msg.value(), depth, out, level);
    }
    return false;
}

ReturnType Printer::with(With const* self, int depth, std::ostream& out, int level) {
    out << (self->async ? "async with " : "with ");

    int i = 0;
    for (auto const& item: self->items) {
        exec(item.context_expr, depth, out, level);

        if (item.optional_vars.has_value()) {
            out << " as ";
            exec(item.optional_vars.value(), depth, out, level);
        }

        if (i + 1 < self->items.size()) {
            out << ", ";
        }
        i += 1;
    }
    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    print_body(self->body, depth, out, level + 1);
    return false;
}

ReturnType Printer::import(Import const* self, int depth, std::ostream& out, int level) {
    out << "import ";

    int i = 0;
    for (auto const& alias: self->names) {
        out << alias.name;

        if (alias.asname.has_value()) {
            out << " as ";
            out << alias.asname.value();
        }

        if (i + 1 < self->names.size()) {
            out << ", ";
        }
        i += 1;
    }
    return false;
}

ReturnType Printer::importfrom(ImportFrom const* self, int depth, std::ostream& out, int level) {
    out << "from ";
    // relative imports: from . import x, from ..pkg import y
    if (self->level.has_value()) {
        out << String(std::size_t(std::max(self->level.value(), 0)), '.');
    }
    if (self->module.has_value()) {
        out << self->module.value();
    }
    out << " import ";

    bool parens = !self->comments.empty();
    if (parens) {
        out << "(";
    }
    elements(out, depth, int(self->names.size()), self->comments, true, [&](int i) {
        Alias const& alias = self->names[i];
        out << alias.name;

        if (alias.asname.has_value()) {
            out << " as ";
            out << alias.asname.value();
        }
    });
    if (parens) {
        out << ")";
    }
    return false;
}

ReturnType Printer::slice(Slice const* self, int depth, std::ostream& out, int level) {
    // a[(1, 2):3]: the bounds are never bare tuples (the subscript prints its slice bare)
    if (self->lower.has_value()) {
        exec(self->lower.value(), depth, out, 0);
    }

    out << ":";

    if (self->upper.has_value()) {
        exec(self->upper.value(), depth, out, 0);
    }

    if (self->step.has_value()) {
        out << ":";
        exec(self->step.value(), depth, out, 0);
    }
    return false;
}

ReturnType Printer::tupleexpr(TupleExpr const* self, int depth, std::ostream& out, int level) {
    // (a,) needs a trailing comma, () needs its parenthesis
    int  n        = int(self->elts.size());
    bool trailing = n == 1;
    // with comments the tuple spans lines: it needs its parentheses
    bool parens = level != -1 || self->elts.empty() || !self->comments.empty();

    out << (parens ? "(" : "");
    elements(out, depth, n, self->comments, true, [&](int i) {
        exec(self->elts[i], depth, out, 0);
    });
    if (trailing && self->comments.empty()) {
        out << ",";
    }
    out << (parens ? ")" : "");
    return false;
}

ReturnType Printer::listexpr(ListExpr const* self, int depth, std::ostream& out, int level) {
    out << "[";
    elements(out, depth, int(self->elts.size()), self->comments, true, [&](int i) {
        exec(self->elts[i], depth, out, 0);
    });
    out << "]";
    return false;
}

// <tag attr="str" attr={value} attr=<elem/>>text {child} <elem/></tag>
// <>fragment</>
ReturnType Printer::xml(XML const* self, int depth, std::ostream& out, int level) {
    out << "<" << self->tag;

    for (Keyword const& attr: self->attributes) {
        out << " " << attr.arg << "=";
        Constant const* cst = cast<Constant>(attr.value);
        if ((cst != nullptr && cst->value.is_type<String>()) || cast<XML>(attr.value) != nullptr) {
            exec(attr.value, depth, out, level);
        } else {
            out << "{";
            exec(attr.value, depth, out, level);
            out << "}";
        }
    }

    if (self->self_closing) {
        out << "/>";
        return false;
    }
    out << ">";

    for (ExprNode const* child: self->children) {
        Constant const* cst = cast<Constant>(child);
        if (cst != nullptr && cst->value.is_type<String>()) {
            out << cst->value.as<String>();
        } else if (cast<XML>(child) != nullptr) {
            exec(child, depth, out, level);
        } else {
            out << "{";
            exec(child, depth, out, level);
            out << "}";
        }
    }

    out << "</" << self->tag << ">";
    return false;
}

ReturnType Printer::setexpr(SetExpr const* self, int depth, std::ostream& out, int level) {
    out << "{";
    elements(out, depth, int(self->elts.size()), self->comments, true, [&](int i) {
        exec(self->elts[i], depth, out, 0);
    });
    out << "}";
    return false;
}

ReturnType Printer::dictexpr(DictExpr const* self, int depth, std::ostream& out, int level) {
    out << "{";
    elements(out, depth, int(self->keys.size()), self->comments, true, [&](int i) {
        // {**a}
        if (self->keys[i] == nullptr) {
            // {**(a or b)}: the operand is an `|` expression
            bool parens = get_precedence(self->values[i]) < 7;
            out << (parens ? "**(" : "**");
            exec(self->values[i], depth, out, 0);
            out << (parens ? ")" : "");
            return;
        }
        exec(self->keys[i], depth, out, 0);
        out << ": ";
        exec(self->values[i], depth, out, 0);
    });
    out << "}";
    return false;
}

ReturnType Printer::matchvalue(MatchValue const* self, int depth, std::ostream& out, int level) {
    exec(self->value, depth, out, level);
    return false;
}

ReturnType
Printer::matchsingleton(MatchSingleton const* self, int depth, std::ostream& out, int level) {
    out << self->value;
    return false;
}

ReturnType
Printer::matchsequence(MatchSequence const* self, int depth, std::ostream& out, int level) {
    auto result = join(", ", self->patterns);

    // (a,) and `case a,:` need the trailing comma to stay a sequence
    if (self->patterns.size() == 1 && self->open != '[') {
        result += ",";
    }

    switch (self->open) {
    case '(': out << "(" << result << ")"; break;
    case '\0': out << result; break;
    default: out << "[" << result << "]"; break;
    }
    return false;
}

ReturnType
Printer::matchmapping(MatchMapping const* self, int depth, std::ostream& out, int level) {
    Array<String> strs;
    strs.reserve(self->keys.size());

    for (int i = 0; i < self->keys.size(); i++) {
        strs.push_back(fmtstr("{}: {}", str(self->keys[i]), str(self->patterns[i])));
    }

    if (self->rest.has_value()) {
        strs.push_back(fmtstr("**{}", self->rest.value()));
    }

    out << "{" << join(", ", strs) << "}";
    return false;
}

ReturnType Printer::matchclass(MatchClass const* self, int depth, std::ostream& out, int level) {
    exec(self->cls, depth, out, level);
    out << "(" << join(", ", self->patterns);

    if (!self->patterns.empty() && !self->kwd_attrs.empty()) {
        out << ", ";
    }

    Array<String> kwdpat;
    kwdpat.reserve(self->kwd_attrs.size());

    for (int i = 0; i < self->kwd_attrs.size(); i++) {
        kwdpat.push_back(fmtstr("{}={}", self->kwd_attrs[i], str(self->kwd_patterns[i])));
    }

    out << join(", ", kwdpat);
    out << ")";
    return false;
}

ReturnType Printer::matchstar(MatchStar const* self, int depth, std::ostream& out, int level) {
    out << "*";

    if (self->name.has_value()) {
        out << self->name.value();
    } else {
        out << "_";
    }
    return false;
}

ReturnType Printer::matchas(MatchAs const* self, int depth, std::ostream& out, int level) {
    
    if (self->pattern.has_value()) {
        exec(self->pattern.value(), depth, out, level);

        if (self->name.has_value()) {
            out << " as " << self->name.value();
        }
    } else if (self->name.has_value()) {
        out << self->name.value();
    } else {
        // wildcard
        out << "_";
    }

    return false;
}

ReturnType Printer::matchor(MatchOr const* self, int depth, std::ostream& out, int level) {
    out << join(" | ", self->patterns);
    return false;
}

ReturnType Printer::ifstmt(If const* self, int depth, std::ostream& out, int level) {
    out << "if ";
    exec_bare(self->test, depth, out, level, Bare::NamedExpr);
    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";
    print_body(self->body, depth, out, level + 1);

    for (int i = 0; i < self->tests.size(); i++) {
        auto& eliftest = self->tests[i];
        auto& elifbody = self->bodies[i];

        out << "\n" << indent(level) << "elif ";

        exec_bare(eliftest, depth, out, level, Bare::NamedExpr);
        out << ":";
        maybe_inline_comment(self->tests_comment[i], depth, out, level, LOC);
        out << "\n";
        print_body(elifbody, depth, out, level + 1);
    }

    if (!self->orelse.empty()) {
        out << "\n" << indent(level) << "else:";
        maybe_inline_comment(self->else_comment, depth, out, level, LOC);
        out << "\n";

        print_body(self->orelse, depth, out, level + 1);
    }
    return false;
}

ReturnType Printer::match(Match const* self, int depth, std::ostream& out, int level) {
    out << "match ";
    exec(self->subject, depth, out, level);
    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    int i = 0;
    for (auto const& case_: self->cases) {
        matchcase(case_, depth, out, level + 1);

        if (i + 1 < self->cases.size()) {
            out << '\n';
        }

        i += 1;
    }
    return false;
}

ReturnType Printer::lambda(Lambda const* self, int depth, std::ostream& out, int level) {
    Arguments const& args = self->args;
    if (args.posonlyargs.size() == 0 && args.args.size() == 0 && !args.vararg.has_value() &&
        args.kwonlyargs.size() == 0 && !args.kwarg.has_value()) {
        out << "lambda: ";  // python: lambda: 1
    } else {
        out << "lambda ";
        arguments(args, depth, out, 0);
        out << ": ";
    }
    PRINT_OPERAND(self->body, get_precedence(self->body) < get_precedence(self));
    return false;
}

ReturnType Printer::ifexp(IfExp const* self, int depth, std::ostream& out, int level) {
    // body and test bind tighter than the conditional expression
    PRINT_OPERAND(self->body, get_precedence(self->body) <= get_precedence(self));
    out << " if ";
    PRINT_OPERAND(self->test, get_precedence(self->test) <= get_precedence(self));
    out << " else ";
    PRINT_OPERAND(self->orelse, get_precedence(self->orelse) < get_precedence(self));
    return false;
}

ReturnType Printer::listcomp(ListComp const* self, int depth, std::ostream& out, int level) {
    out << "[";
    // [(a, b) for ...]: the element of a comprehension is never a bare tuple
    exec(self->elt, depth, out, 0);

    out << join(" ", self->generators);

    out << "]";
    return false;
}

ReturnType Printer::setcomp(SetComp const* self, int depth, std::ostream& out, int level) {
    out << "{";
    exec(self->elt, depth, out, 0);

    out << join(" ", self->generators);

    out << "}";
    return false;
}

ReturnType
Printer::generateexpr(GeneratorExp const* self, int depth, std::ostream& out, int level) {
    out << "(";
    exec(self->elt, depth, out, 0);

    out << join(" ", self->generators);

    out << ")";
    return false;
}

ReturnType Printer::dictcomp(DictComp const* self, int depth, std::ostream& out, int level) {
    out << "{";
    exec(self->key, depth, out, 0);
    out << ": ";
    exec(self->value, depth, out, 0);

    out << join(" ", self->generators);
    out << "}";
    return false;
}

ReturnType Printer::await(Await const* self, int depth, std::ostream& out, int level) {
    out << "await ";
    // await (a + b): the operand is a primary
    PRINT_OPERAND(self->value, get_precedence(self->value) < 1000);
    return false;
}

// f((yield)): a yield is parenthesized everywhere but as a statement or an assigned value
ReturnType Printer::yield(Yield const* self, int depth, std::ostream& out, int level) {
    self_parens(self, out, [&]() {
        out << "yield";
        if (self->value.has_value()) {
            out << " ";
            exec(self->value.value(), depth, out, -1);  // yield a, b
        }
    });
    return false;
}

ReturnType Printer::yieldfrom(YieldFrom const* self, int depth, std::ostream& out, int level) {
    self_parens(self, out, [&]() {
        out << "yield from ";
        exec(self->value, depth, out, 0);
    });
    return false;
}

// python's repr() of a str: single quotes unless the text has some and no double quote
static std::string python_repr(String const& text) {
    bool single = text.find('\'') != String::npos;
    bool dbl    = text.find('"') != String::npos;
    char quote  = single && !dbl ? '"' : '\'';
    std::string out(1, quote);
    for (char ch: text) {
        unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch == quote) {
                out += '\\';
                out += ch;
            } else if (c < 0x20 || c == 0x7f) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\x%02x", c);
                out += buf;
            } else {
                out += ch;
            }
        }
    }
    out += quote;
    return out;
}

ReturnType Printer::constant(Constant const* self, int depth, std::ostream& out, int level) {
    static int strtid = meta::type_id<String>();

    if (python_strings && self->value.tag == strtid) {
        out << python_repr(self->value.as<String const&>());
        return false;
    }

    // the literal as written
    if (!self->source.empty()) {
        out << self->source;
        return false;
    }

    // the constant holds the decoded value, print it back as a valid literal
    if (self->value.tag == strtid) {
        out << quote_string(self->value.as<String const&>());
        return false;
    }
    out << self->value;
    return false;
}

Printer::ExprRet
Printer::placeholder(Placeholder_t* self, int depth, std::ostream& out, int level) {
    return false;
}

// (x := 1): parenthesized but as a call argument or an if / while test
ReturnType Printer::namedexpr(NamedExpr const* self, int depth, std::ostream& out, int level) {
    self_parens(self, out, [&]() {
        exec(self->target, depth, out, level);
        out << " := ";
        exec(self->value, depth, out, 0);  // x := (1, 2)
    });
    return false;
}

ReturnType Printer::classdef(ClassDef const* self, int depth, std::ostream& out, int level) {
    int k = 0;
    for (auto decorator: self->decorator_list) {
        if (k > 0) {
            out << indent(level);
        }

        out << "@";
        exec(decorator.expr, depth, out, level);
        maybe_inline_comment(decorator.comment, depth, out, level, LOC);
        out << "\n";
        k += 1;
    }

    if (!self->decorator_list.empty()) {
        out << indent(level);
    }

    // lowered code: class C[T] is stored in a temporary, `C` is not bound
    if (self->store_as != StringRef()) {
        out << "# " << self->name << " is stored in " << self->store_as << "\n" << indent(level);
    }

    out << "class " << self->name;
    type_params(self->type_params, depth, out);
    int  nbases = int(self->bases.size());
    int  n      = nbases + int(self->keywords.size());
    bool parens = n > 0 || !self->comments.empty();
    if (parens) {
        out << '(';
    }

    elements(out, depth, n, self->comments, true, [&](int i) {
        if (i < nbases) {
            exec(self->bases[i], depth, out, 0);
            return;
        }
        // class C(**kwargs) has no name
        Keyword const& kw = self->keywords[i - nbases];
        if (kw.arg) {
            out << kw.arg << "=";
        } else {
            out << "**";
        }
        exec(kw.value, depth, out, 0);
    });

    if (parens) {
        out << ')';
    }

    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    if (self->docstring.has_value()) {
        Docstring const& doc = self->docstring.value();
        out << indent(level + 1) << docstring_literal(doc);

        maybe_inline_comment(doc.comment, depth, out, level, LOC);
        out << "\n";
    }

    print_body(self->body, depth, out, level + 1, self->docstring.has_value());
    return false;
}

ReturnType Printer::functiondef(FunctionDef const* self, int depth, std::ostream& out, int level) {
    int k = 0;
    for (auto decorator: self->decorator_list) {
        if (k > 0) {
            out << indent(level);
        }

        out << "@";
        exec(decorator.expr, depth, out, level);
        maybe_inline_comment(decorator.comment, depth, out, level, LOC);
        out << "\n";
        k += 1;
    }

    if (!self->decorator_list.empty()) {
        out << indent(level);
    }

    // lowered code: def f[T]() is stored in a temporary, `f` is not bound
    if (self->store_as != StringRef()) {
        out << "# " << self->name << " is stored in " << self->store_as << "\n" << indent(level);
    }

    out << (self->async ? "async def " : "def ") << self->name;
    type_params(self->type_params, depth, out);
    out << "(";
    arguments(self->args, depth, out, level);
    out << ")";

    if (self->returns.has_value()) {
        out << " -> ";
        exec(self->returns.value(), depth, out, level);
    }

    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    if (self->docstring.has_value()) {
        Docstring const& doc = self->docstring.value();
        out << indent(level + 1) << docstring_literal(doc);

        maybe_inline_comment(doc.comment, depth, out, level, LOC);
        out << "\n";
    }

    print_body(self->body, depth, out, level + 1, self->docstring.has_value());
    return false;
}

ReturnType Printer::inlinestmt(Inline const* self, int depth, std::ostream& out, int level) {
    // the indentation was already printed by print_body
    int k = 0;
    for (auto const& stmt: self->body) {
        exec(stmt, depth, out, level);

        if (k + 1 < self->body.size()) {
            out << "; ";
        }

        k += 1;
    }

    return false;
}

ReturnType Printer::forstmt(For const* self, int depth, std::ostream& out, int level) {
    out << (self->async ? "async for " : "for ");
    exec(self->target, depth, out, -1);
    out << " in ";
    exec(self->iter, depth, out, -1);
    out << ":";

    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    print_body(self->body, depth, out, level + 1);

    if (!self->orelse.empty()) {
        out << '\n';
        out << indent(level) << "else:";
        maybe_inline_comment(self->else_comment, depth, out, level, LOC);
        out << "\n";
        print_body(self->orelse, depth, out, level + 1);
    }

    return false;
}

ReturnType Printer::trystmt(Try const* self, int depth, std::ostream& out, int level) {
    out << "try:";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";

    print_body(self->body, depth, out, level + 1);

    for (auto const& handler: self->handlers) {
        excepthandler(handler, depth, out, level, self->is_star);
    }

    if (!self->orelse.empty()) {
        out << "\n" << indent(level) << "else:";
        maybe_inline_comment(self->else_comment, depth, out, level, LOC);
        out << "\n";
        print_body(self->orelse, depth, out, level + 1);
    }

    if (!self->finalbody.empty()) {
        out << "\n" << indent(level) << "finally:";
        maybe_inline_comment(self->finally_comment, depth, out, level, LOC);
        out << "\n";
        print_body(self->finalbody, depth, out, level + 1);
    }

    return false;
}

ReturnType Printer::compare(Compare const* self, int depth, std::ostream& out, int level) {
    // comparison are chained: a < (b < c) needs parenthesis
    int sself = get_precedence(self);
    PRINT_OPERAND(self->left, get_precedence(self->left) <= sself);
    int n = int(self->comparators.size());

    for (int i = 0; i < self->ops.size(); i++) {
        print_op(out, self->ops[i]);

        // this can happen when the user does not finish writing the expression
        if (i < n) {
            PRINT_OPERAND(self->comparators[i], get_precedence(self->comparators[i]) <= sself);
        }
    }

    return false;
}

ReturnType Printer::binop(BinOp const* self, int depth, std::ostream& out, int level) {
    // a - (b - c) needs parenthesis, ** is right associative: (a ** b) ** c
    auto parens = [](BinOp const* node, bool& lhs, bool& rhs) {
        bool right_assoc = node->op == BinaryOperator::Pow;
        auto sself       = get_precedence(node);
        lhs = right_assoc ? get_precedence(node->left) <= sself : get_precedence(node->left) < sself;
        rhs = right_assoc ? get_precedence(node->right) < sself : get_precedence(node->right) <= sself;
    };

    // a + b + c + ...: the left operands printed without parentheses are printed by a loop, a
    // sum of thousands of terms does not recurse once per term
    Array<BinOp const*> chain;
    BinOp const*        node = self;
    while (true) {
        chain.push_back(node);
        bool         lhs   = false;
        bool         rhs   = false;
        BinOp const* inner = cast<BinOp>(node->left);
        parens(node, lhs, rhs);
        if (inner == nullptr || lhs) {
            break;
        }
        node = inner;
    }

    for (int i = int(chain.size()) - 1; i >= 0; i--) {
        BinOp const* item = chain[i];
        bool         lhs  = false;
        bool         rhs  = false;
        parens(item, lhs, rhs);

        if (i == int(chain.size()) - 1) {
            out << (lhs ? "(" : "");
            exec(item->left, depth, out, level);
            out << (lhs ? ")" : "");
        }
        print_op(out, item->op, false);
        out << (rhs ? "(" : "");
        exec(item->right, depth, out, level);
        out << (rhs ? ")" : "");
    }
    return false;
}

ReturnType
Printer::invalidstmt(InvalidStatement const* self, int depth, std::ostream& out, int level) {
    //
    if (!self->tokens.empty()) {
        Unlex unlex;
        unlex.format(out, self->tokens);
    }
    return false;
}

ReturnType Printer::boolop(BoolOp const* self, int depth, std::ostream& out, int level) {

    int m = self->opcount + 1;

    int n = int(self->values.size());
    for (int i = 0; i < m; i++) {

        if (i < n) {
            PRINT_OPERAND(self->values[i], get_precedence(self->values[i]) <= get_precedence(self));
        }

        if (i < m - 1) {
            print_op(out, self->op);
        }
    }

    return false;
}

ReturnType Printer::unaryop(UnaryOp const* self, int depth, std::ostream& out, int level) {
    print_op(out, self->op);
    // -x, +x, ~x but `not x`
    if (self->op == UnaryOperator::Not) {
        out << " ";
    }
    PRINT_OPERAND(self->operand, get_precedence(self->operand) < get_precedence(self));

    return false;
}

ReturnType Printer::whilestmt(While const* self, int depth, std::ostream& out, int level) {
    out << "while ";
    exec_bare(self->test, depth, out, level, Bare::NamedExpr);
    out << ":";
    maybe_inline_comment(self->comment, depth, out, level, LOC);
    out << "\n";
    print_body(self->body, depth, out, level + 1);

    if (!self->orelse.empty()) {
        out << '\n' << indent(level) << "else:";
        maybe_inline_comment(self->else_comment, depth, out, level, LOC);
        out << "\n";
        print_body(self->orelse, depth, out, level + 1);
    }

    return false;
}

ReturnType Printer::returnstmt(Return const* self, int depth, std::ostream& out, int level) {
    out << "return";

    if (self->value.has_value()) {
        out << " ";
        exec(self->value.value(), depth, out, -1);
    }

    return false;
}

ReturnType Printer::deletestmt(Delete const* self, int depth, std::ostream& out, int level) {
    out << "del ";

    for (int i = 0; i < self->targets.size(); i++) {
        exec(self->targets[i], depth, out, level);

        if (i < self->targets.size() - 1)
            out << ", ";
    }

    return false;
}

ReturnType Printer::augassign(AugAssign const* self, int depth, std::ostream& out, int level) {
    exec(self->target, depth, out, -1);
    print_op(out, self->op, true);
    out << "= ";
    exec_bare(self->value, depth, out, -1, Bare::Yield);
    return false;
}

ReturnType Printer::assign(Assign const* self, int depth, std::ostream& out, int level) {
    // a = b = value
    for (ExprNode* target: self->targets) {
        exec(target, depth, out, -1);
        out << " = ";
    }
    exec_bare(self->value, depth, out, -1, Bare::Yield);
    return false;
}

ReturnType Printer::annassign(AnnAssign const* self, int depth, std::ostream& out, int level) {
    exec(self->target, depth, out, level);
    out << ": ";

    exec(self->annotation, depth, out, level);
    if (self->value.has_value()) {
        out << " = ";
        exec_bare(self->value.value(), depth, out, level, Bare::Yield);
    }

    return false;
}

ReturnType Printer::pass(Pass const* self, int depth, std::ostream& out, int level) {
    out << "pass";
    return false;
}

ReturnType Printer::breakstmt(Break const* self, int depth, std::ostream& out, int level) {
    out << "break";
    return false;
}

ReturnType Printer::continuestmt(Continue const* self, int depth, std::ostream& out, int level) {
    out << "continue";
    return false;
}

ReturnType Printer::exprstmt(Expr const* self, int depth, std::ostream& out, int level) {
    if (self->value != nullptr)
        exec_bare(self->value, depth, out, -1, Bare::Yield);

    return false;
}

ReturnType Printer::global(Global const* self, int depth, std::ostream& out, int level) {
    out << "global " << join(", ", self->names);
    return false;
}

ReturnType Printer::nonlocal(Nonlocal const* self, int depth, std::ostream& out, int level) {
    out << "nonlocal " << join(", ", self->names);
    return false;
}

// type X[T: int, *Ts, **P] = value
ReturnType Printer::typealias(TypeAlias const* self, int depth, std::ostream& out, int level) {
    out << "type " << self->name;
    type_params(self->type_params, depth, out);
    out << " = ";
    exec(self->value, depth, out, 0);  // type X = (int, str)
    return false;
}

ReturnType Printer::arrow(Arrow const* self, int depth, std::ostream& out, int level) {
    out << '(' << join<ExprNode*>(", ", self->args) << ") -> ";
    out << str(self->returns);
    return false;
}

ReturnType Printer::dicttype(DictType const* self, int depth, std::ostream& out, int level) {
    out << "Dict[";
    out << str(self->key);
    out << ", ";
    out << str(self->value) << "]";
    return false;
}

ReturnType Printer::settype(SetType const* self, int depth, std::ostream& out, int level) {
    out << "Set[";
    out << str(self->value) << "]";
    return false;
}

ReturnType Printer::name(Name const* self, int depth, std::ostream& out, int level) {
    out << self->id;
    // if (self->load_id >= 0) { 
    //     int debruijn_idx = self->load_id - self->store_id;
    //     out << "[" << debruijn_idx << "]";
    // }
    return false;
}

ReturnType Printer::arraytype(ArrayType const* self, int depth, std::ostream& out, int level) {
    out << "Array[";
    out << str(self->value) << "]";
    return false;
}

ReturnType Printer::tupletype(TupleType const* self, int depth, std::ostream& out, int level) {
    out << "Tuple[";
    out << join<ExprNode*>(", ", self->types) << "]";
    return false;
}

ReturnType Printer::builtintype(BuiltinType const* self, int depth, std::ostream& out, int level) {
    out << self->name;
    return false;
}

// Literal part of a f-string, as written when it was parsed
static String fstring_literal(Constant const* cst, char quote) {
    if (!cst->source.empty()) {
        return cst->source;
    }
    return escape_string(cst->value.as<String>(), quote, true);
}

ReturnType Printer::joinedstr(JoinedStr const* self, int depth, std::ostream& out, int level) {
    // the values [begin, end) of one f-string literal
    auto print_values = [&](std::size_t begin, std::size_t end, String const& quote) {
        for (std::size_t i = begin; i < end; i++) {
            ExprNode* val = self->values[i];

            if (Constant* cst = cast<Constant>(val)) {
                // the text of a self documenting expression f"{x=}" is printed by the
                // FormattedValue
                if (i + 1 < end) {
                    FormattedValue* next = cast<FormattedValue>(self->values[i + 1]);
                    if (next != nullptr && !next->debug_text.empty() && cst->value.is_type<String>() &&
                        cst->value.as<String>() == next->debug_text) {
                        continue;
                    }
                }
                out << fstring_literal(cst, quote[0]);
            } else {
                exec(val, depth, out, level);
            }
        }
    };

    // implicit concatenation: "a" f"{b}"
    if (!self->parts.empty()) {
        for (std::size_t p = 0; p < self->parts.size(); p++) {
            JoinedStr::Part const& part = self->parts[p];
            std::size_t begin = std::min(std::size_t(part.start), self->values.size());
            std::size_t end   = p + 1 < self->parts.size()
                                    ? std::min(std::size_t(self->parts[p + 1].start), self->values.size())
                                    : self->values.size();
            if (p > 0) {
                out << " ";
            }

            if (part.fstring) {
                String quote = part.quote.empty() ? String("\"") : part.quote;
                out << (part.prefix.empty() ? String("f") : part.prefix) << quote;
                print_values(begin, end, quote);
                out << quote;
                continue;
            }

            for (std::size_t i = begin; i < end; i++) {
                exec(self->values[i], depth, out, level);
            }
        }
        return false;
    }

    String prefix = self->prefix.empty() ? String("f") : self->prefix;
    String quote  = self->quote.empty() ? String("\"") : self->quote;

    out << prefix << quote;
    print_values(0, self->values.size(), quote);
    out << quote;
    return false;
}

ReturnType
Printer::formattedvalue(FormattedValue const* self, int depth, std::ostream& out, int indent) {
    out << "{";
    if (!self->debug_text.empty()) {
        // f"{x = }": the expression and the `=` as written
        out << self->debug_text;
    } else if (self->value != nullptr &&
               self->value->kind == NodeKind::Lambda) {
        // f"{(lambda: 1)}": without parentheses the `:` starts the format spec
        // (a NamedExpr prints its own)
        out << "(";
        exec(self->value, depth, out, indent);
        out << ")";
    } else {
        exec(self->value, depth, out, indent);
    }

    if (self->conversion.has_value() && self->conversion.value() != ConversionKind::None &&
        !self->implicit_conversion) {
        out << "!" << char(self->conversion.value());
    }

    // f"{a}" has no format spec
    if (self->format_spec == nullptr) {
        out << "}";
        return false;
    }

    out << ":";

    for (auto* val: self->format_spec->values) {
        if (Constant* cst = cast<Constant>(val)) {
            out << fstring_literal(cst, '"');
        } else {
            out << "{";
            exec(val, depth, out, indent);
            out << "}";
        }
    }

    out << "}";
    return false;
}

ReturnType Printer::classtype(ClassType const* self, int depth, std::ostream& out, int level) {
    out << self->def->name;
    return false;
}

ReturnType Printer::exported(Exported const* self, int depth, std::ostream& out, int level) {
    // exec(self->node, depth, out, level);
    return false;
}

ReturnType Printer::condjump(CondJump_t* n, int depth, std::ostream& out, int level) {
    out << "condjump(";
    exec(n->condition, depth, out, level);
    out << ", ";
    out << n->then_jmp;
    out << ", ";
    out << n->else_jmp;
    out << ")";

    return false; 
}
ReturnType Printer::jump(Jump_t* n, int depth, std::ostream& out, int level) {
    out << "jump(";
    out << n->destination;
    out << ")";
    return false; 
}
ReturnType Printer::vmstmt(VMStmt_t* n, int depth, std::ostream& out, int level) {
    return exec(n->stmt, depth, out, level); 
}
ReturnType Printer::nativefunction(VMNativeFunction_t* n, int depth, std::ostream& out, int level) {
    out << "nativefunction";

    return false; 
}

// Helper
// ==================================================

// String Node::__str__() const {
//     StringStream ss;
//     if (kind <= NodeKind::Invalid) {
//         kwerror(outlog(), "Node is invalid");
//         return "<Invalid>";
//     }
//     Printer p;
//     p.Super::exec<bool>(this, 0, ss, 0);
//     return ss.str();
// }

// void Node::print(std::ostream &out, int indent) const {
//     out << "<not-implemented:";
//     out << str(kind);
//     out << ">";
// }

void print_op(std::ostream& out, BoolOperator op) {
    // clang-format off
    switch (op) {
    case BoolOperator::And:   out << " and "; return;
    case BoolOperator::Or:    out << " or " ; return;
    case BoolOperator::None:  out << " <Bool:None> " ; return;
    }
    // clang-format on
}

void print_op(std::ostream& out, BinaryOperator op, bool aug) {
    // clang-format off
    switch (op) {
    case BinaryOperator::Add:       out << " +"; break;
    case BinaryOperator::Sub:       out << " -"; break;
    case BinaryOperator::Mult:      out << " *"; break;
    case BinaryOperator::MatMult:   out << " @"; break;
    case BinaryOperator::Div:       out << " /"; break;
    case BinaryOperator::Mod:       out << " %"; break;
    case BinaryOperator::Pow:       out << " **";  break;
    case BinaryOperator::LShift:    out << " <<";  break;
    case BinaryOperator::RShift:    out << " >>";  break;
    case BinaryOperator::BitOr:     out << " |";   break;
    case BinaryOperator::BitXor:    out << " ^";   break;
    case BinaryOperator::BitAnd:    out << " &";   break;
    case BinaryOperator::FloorDiv:  out << " //";  break;
    case BinaryOperator::EltMult:   out << " .*";  break;
    case BinaryOperator::EltDiv:    out << " ./";  break;
    case BinaryOperator::None:      out << " <Binary:None>"; break;
    }
    // clang-format on

    if (!aug) {
        out << " ";
    }
}

void print_op(std::ostream& out, CmpOperator op) {
    // clang-format off
    switch (op) {
    case CmpOperator::None:     out << " <Cmp:None> "; return;
    case CmpOperator::Eq:       out << " == ";  return;
    case CmpOperator::NotEq:    out << " != ";  return;
    case CmpOperator::Lt:       out << " < ";   return;
    case CmpOperator::LtE:      out << " <= ";  return;
    case CmpOperator::Gt:       out << " > ";   return;
    case CmpOperator::GtE:      out << " >= ";  return;
    case CmpOperator::Is:       out << " is ";  return;
    case CmpOperator::IsNot:    out << " is not ";  return;
    case CmpOperator::In:       out << " in ";      return;
    case CmpOperator::NotIn:    out << " not in ";  return;
    }
    // clang-format on
}

void print_op(std::ostream& out, UnaryOperator op) {
    // clang-format off
    switch (op) {
    case UnaryOperator::None:   out << "<Unary:None>"; return;
    case UnaryOperator::Invert: out << "~"; return;
    case UnaryOperator::Not:    out << "not"; return;
    case UnaryOperator::UAdd:   out << "+"; return;
    case UnaryOperator::USub:   out << "-"; return;
    }
    // clang-format on
}

void comprehension(Printer& p, Comprehension const& self, int depth, std::ostream& out, int level) {
    out << (self.is_async ? " async for " : " for ");
    p.exec(self.target, depth, out, level);

    // [x for x in (lambda: y)]: the iterable and the conditions are `or` expressions,
    // a lambda or a conditional expression needs parentheses (a tuple prints its own)
    auto operand = [&](ExprNode const* expr) {
        int  prec   = get_precedence(expr);
        bool parens = prec >= 0 && prec < 3;
        if (parens) {
            out << "(";
        }
        p.exec(expr, depth, out, 0);
        if (parens) {
            out << ")";
        }
    };

    out << " in ";
    operand(self.iter);

    for (auto* expr: self.ifs) {
        out << " if ";
        operand(expr);
    }
}

void Printer::keyword(Keyword const& self, int depth, std::ostream& out, int level) {
    out << self.arg;
    if (self.value != nullptr) {
        out << " = ";
        exec(self.value, depth, out, level);
    }
}

void Printer::alias(Alias const& self, int depth, std::ostream& out, int level) {
    out << self.name;
    if (self.asname.has_value()) {
        out << " as " << self.asname.value();
    }
}

ReturnType
Printer::functiontype(FunctionType const* self, int depth, std::ostream& out, int indent) {
    return false;
}

ReturnType Printer::expression(Expression const* self, int depth, std::ostream& out, int level) {
    return false;
}

ReturnType Printer::interactive(Interactive const* self, int depth, std::ostream& out, int level) {
    return false;
}

void Printer::withitem(WithItem const& self, int depth, std::ostream& out, int level) {
    exec(self.context_expr, depth, out, level);
    if (self.optional_vars.has_value()) {
        out << " as ";
        exec(self.optional_vars.value(), depth, out, level);
    }
}

ReturnType Printer::comment(Comment const* n, int depth, std::ostream& out, int level) {
    out << "#" << n->comment;
    return false;
}

// [T: int, *Ts, **P] of type X[...], def f[...](), class C[...]
void Printer::type_params(Array<TypeParam> const& params, int depth, std::ostream& out) {
    if (params.empty()) {
        return;
    }
    out << "[";
    int k = 0;
    for (TypeParam const& param: params) {
        if (k++ > 0) {
            out << ", ";
        }
        out << (param.kind == TypeParam::TypeVarTuple ? "*" : param.kind == TypeParam::ParamSpec ? "**" : "");
        out << param.name;
        if (param.bound != nullptr) {
            out << ": ";
            exec(param.bound, depth, out, 0);  // T: (int, str)
        }
    }
    out << "]";
}

void Printer::arguments(Arguments const& self, int depth, std::ostream& out, int level) {
    // the elements: the arguments and the markers `/` and `*` (nullptr)
    struct Element {
        Arg const*      arg   = nullptr;
        ArgumentKind    kind  = ArgumentKind::None;
        ExprNode const* value = nullptr;
        char const*     marker = nullptr;
    };
    Array<Element> items;
    ArgumentKind   prev = ArgumentKind::None;

    self.visit([&](ArgumentIter<true> const& iter) {
        ArgumentKind kind = iter.kind;

        if (prev == ArgumentKind::PosOnly && kind != ArgumentKind::PosOnly) {
            items.push_back(Element{nullptr, ArgumentKind::None, nullptr, "/"});
            prev = ArgumentKind::None;
        }

        // keyword only arguments without a *args: def f(a, *, c)
        if (kind == ArgumentKind::KwOnly && prev != ArgumentKind::VarArg &&
            prev != ArgumentKind::KwOnly) {
            items.push_back(Element{nullptr, ArgumentKind::None, nullptr, "*"});
        }

        items.push_back(Element{&iter.arg, kind, iter.value, nullptr});
        prev = kind;
    });

    // only positional only arguments: def f(a, /)
    if (prev == ArgumentKind::PosOnly) {
        items.push_back(Element{nullptr, ArgumentKind::None, nullptr, "/"});
    }

    elements(out, depth, int(items.size()), self.comments, true, [&](int i) {
        Element const& item = items[i];
        if (item.marker != nullptr) {
            out << item.marker;
            return;
        }
        Arg const& arg = *item.arg;

        if (item.kind == ArgumentKind::VarArg) {
            out << "*";
        } else if (item.kind == ArgumentKind::KwArg) {
            out << "**";
        }

        out << arg.arg;
        if (arg.annotation.has_value()) {
            out << ": ";
            exec(arg.annotation.value(), depth, out, level);
        }

        if (item.value) {
            if (arg.annotation.has_value()) {
                out << " = ";
            } else {
                out << "=";
            }
            exec(item.value, depth, out, level);
        }
    });
}

// Python precedence, higher binds tighter (see lexer.cpp)
int get_precedence(Node const* node) {
    if (node == nullptr) {
        return 1000;
    }

    // clang-format off
    switch (node->kind) {
    case NodeKind::TupleExpr: return -1;  // a, b needs parenthesis everywhere but at the top level
    // NamedExpr, Yield and YieldFrom print their own parentheses
    case NodeKind::Lambda:    return 1;
    case NodeKind::IfExp:     return 2;
    case NodeKind::BoolOp:    return ((BoolOp*)(node))->op == BoolOperator::Or ? 3 : 4;
    case NodeKind::Compare:   return 6;
    case NodeKind::UnaryOp:   return ((UnaryOp*)(node))->op == UnaryOperator::Not ? 5 : 13;
    case NodeKind::Await:     return 15;
    case NodeKind::BinOp: {
        switch (((BinOp*)(node))->op) {
            case BinaryOperator::BitOr:    return 7;
            case BinaryOperator::BitXor:   return 8;
            case BinaryOperator::BitAnd:   return 9;
            case BinaryOperator::LShift:
            case BinaryOperator::RShift:   return 10;
            case BinaryOperator::Add:
            case BinaryOperator::Sub:      return 11;
            case BinaryOperator::Pow:      return 14;
            default:                       return 12;  // * / // % @
        }
    }
    default: return 1000;
    }
    // clang-format on
}

// operator<< is used by the diagnostics and the logs: a node nested too deeply to be printed
// is shown as `...` (print() throws RecursionDepthError)
template <typename T>
static std::ostream& print_or_ellipsis(std::ostream& out, T const& obj) {
    StringStream ss;
    try {
        Printer p;
        p.exec(&obj, 0, ss, 0);
    } catch (RecursionDepthError const&) {
        return out << "...";
    }
    return out << ss.str();
}

std::ostream& operator<<(std::ostream& out, VMNode const& obj) { return print_or_ellipsis(out, obj); }
std::ostream& operator<<(std::ostream& out, ExprNode const& obj) { return print_or_ellipsis(out, obj); }
std::ostream& operator<<(std::ostream& out, Pattern const& obj) { return print_or_ellipsis(out, obj); }
std::ostream& operator<<(std::ostream& out, StmtNode const& obj) { return print_or_ellipsis(out, obj); }
std::ostream& operator<<(std::ostream& out, ModNode const& obj) { return print_or_ellipsis(out, obj); }

std::ostream& operator<<(std::ostream& out, Node const& obj) {
    StringStream ss;
    try {
        Printer p;
        p.exec<bool>(&obj, 0, ss, 0);
    } catch (RecursionDepthError const&) {
        return out << "...";
    }
    return out << ss.str();
}

void print(Node const* obj, std::ostream& out) {
    Printer p;
    p.exec<bool>(obj, 0, out, 0);
}
void print(ExprNode const* obj, std::ostream& out) {
    Printer p;
    p.exec(obj, 0, out, 0);
}
void unparse(ExprNode const* obj, std::ostream& out) {
    Printer p;
    p.python_strings = true;
    p.exec(obj, 0, out, 0);
}
void print(Pattern const* obj, std::ostream& out) {
    Printer p;
    p.exec(obj, 0, out, 0);
}
void print(StmtNode const* obj, std::ostream& out) {
    Printer p;
    p.exec(obj, 0, out, 0);
}
void print(ModNode const* obj, std::ostream& out) {
    Printer p;
    p.exec(obj, 0, out, 0);
}

// str() is used by the diagnostics: a node nested too deeply to be printed is shown as `...`
// (print() throws RecursionDepthError)
String str(ExprNode const* obj) {
    StringStream ss;
    try {
        print(obj, ss);
    } catch (RecursionDepthError const&) {
        return String("...");
    }
    return ss.str();
}

String str(Node const* obj) {
    if (obj != nullptr) {
        StringStream ss;
        try {
            print(obj, ss);
        } catch (RecursionDepthError const&) {
            return String("...");
        }
        return ss.str();
    }
    return String("None");
}

}  // namespace lython
