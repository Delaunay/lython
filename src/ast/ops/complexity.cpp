#include "ast/complexity.h"

#include "ast/nodes.h"
#include "ast/visitor.h"
#include "utilities/names.h"

using namespace lython;

// The pass is in its own namespace: the header generator reflects every struct of src/ast, and
// a `Complexity` in `lython` would have its methods registered as members of the AST nodes
// (`BoolOp::boolop`, ...) -- the generated.cpp would not compile.
namespace complexity {

struct ComplexityTrait {
    using Trace   = std::false_type;
    using StmtRet = int;
    using ExprRet = int;
    using ModRet  = int;
    using PatRet  = int;

    enum
    { MaxRecursionDepth = LY_MAX_VISITOR_RECURSION_DEPTH };
};

#define ReturnType int

// Read only pass: it never copies a node, it only adds up the decision points of the function
// it is inside of. The accumulator is per function, not per node, so every method returns 0.
struct Complexity: BaseVisitor<Complexity, true, ComplexityTrait> {
    // the records, in source order
    Array<FunctionComplexity> out;

    // the enclosing names, outermost first: the module, a `Class`, a `f`; a lambda is
    // `f.<lambda>`. The module name is the stem of the file the module was parsed from
    Array<String> scope;

    // the function being measured
    int points     = 0;  // the decision points of the body
    int statements = 0;  // the statements of the body
    int max_depth  = 0;  // the maximum nesting depth of the body

    // the second argument of a visitor method is the *nesting of the block the node is in*
    // (the `Ctx` below), not the recursion depth of the visitor: the base visitor forwards its
    // arguments to the method it dispatches to, so the same int reaches every nested method.
    // The statements of the body of a block are at the depth of that block, a block inside a
    // block is one deeper.
    //
    // The `Ctx` of a block is made by `Ctx::block(depth)`, where `depth` is the depth of the
    // enclosing block: the statements of this block are then at that depth and the blocks of its
    // statements (`Ctx::inner()`) one deeper. Passing the depth of the enclosing block and not a
    // fixed 1 is what makes the depth of a nested block grow.
    struct Ctx {
        int depth = 1;
        static Ctx block(int depth) { return Ctx{depth}; }
        // the block one deeper than this one: the body of a block statement
        Ctx inner() const { return Ctx{depth + 1}; }
    };

    // a statement of the block: one, at the depth of the block's body. A comment line of the
    // source is not a statement: the parser writes it in the body of the block it is indented
    // like as an `Expr` whose value is a `Comment` (`Parser::parse_body`), it is neither counted
    // nor walked (it carries no expression)
    static bool is_comment(StmtNode* stmt) {
        if (stmt == nullptr) {
            return true;
        }
        if (stmt->kind == NodeKind::Comment) {
            return true;
        }
        if (stmt->kind == NodeKind::Expr) {
            auto const* expr = reinterpret_cast<Expr const*>(stmt);
            return expr->value != nullptr && expr->value->kind == NodeKind::Comment;
        }
        return false;
    }

    ReturnType walk(Array<StmtNode*> const& body, Ctx const& ctx) {
        int level = ctx.depth;
        for (StmtNode* stmt: body) {
            if (is_comment(stmt)) {
                continue;
            }
            statements += 1;
            if (level > max_depth) {
                max_depth = level;
            }
            exec(stmt, level);
        }
        return 0;
    }

    // the expressions of a comprehension clause: its target, its iterable and its conditions
    // (the target is a name, the iterable and the conditions are expressions). The element of
    // the comprehension is not part of a clause, it is walked by `comprehension`
    ReturnType walk(Comprehension const& gen, Ctx const& ctx) {
        exec(gen.target, ctx.depth);
        exec(gen.iter, ctx.depth);
        for (ExprNode* condition: gen.ifs) {
            exec(condition, ctx.depth);
        }
        return 0;
    }

    ReturnType walk(Array<ExprNode*> const& elts, Ctx const& ctx) {
        for (ExprNode* elt: elts) {
            exec(elt, ctx.depth);
        }
        return 0;
    }

    // `case _` and `case *_` bind nothing: they are not a decision
    static bool wildcard(Pattern const* pattern) {
        if (pattern == nullptr) {
            return false;
        }
        if (pattern->kind == NodeKind::MatchAs) {
            auto const* as = reinterpret_cast<MatchAs const*>(pattern);
            return !as->name.has_value();
        }
        if (pattern->kind == NodeKind::MatchStar) {
            auto const* star = reinterpret_cast<MatchStar const*>(pattern);
            return !star->name.has_value();
        }
        return false;
    }

    // the expressions of a pattern: the value of `case 1`, the keys of `case {"a": pat}`, the
    // class and the arguments of `case Point(x=1)`. A pattern is not a decision of its own (only
    // the `case` is), but an `and` / `or` / conditional expression inside it is
    ReturnType walk(Pattern const* pattern, Ctx const& ctx) {
        if (pattern == nullptr) {
            return 0;
        }
        switch (pattern->kind) {
        case NodeKind::MatchValue:
            exec(reinterpret_cast<MatchValue const*>(pattern)->value, ctx.depth);
            break;
        case NodeKind::MatchSequence:
            for (Pattern* sub: reinterpret_cast<MatchSequence const*>(pattern)->patterns) {
                walk(sub, ctx);
            }
            break;
        case NodeKind::MatchMapping: {
            auto const* mapping = reinterpret_cast<MatchMapping const*>(pattern);
            for (ExprNode* key: mapping->keys) {
                exec(key, ctx.depth);
            }
            for (Pattern* sub: mapping->patterns) {
                walk(sub, ctx);
            }
            break;
        }
        case NodeKind::MatchClass: {
            auto const* cls = reinterpret_cast<MatchClass const*>(pattern);
            exec(cls->cls, ctx.depth);
            for (Pattern* sub: cls->patterns) {
                walk(sub, ctx);
            }
            for (Pattern* sub: cls->kwd_patterns) {
                walk(sub, ctx);
            }
            break;
        }
        case NodeKind::MatchAs: {
            auto const* as = reinterpret_cast<MatchAs const*>(pattern);
            if (as->pattern.has_value()) {
                walk(as->pattern.value(), ctx);
            }
            break;
        }
        case NodeKind::MatchOr:
            for (Pattern* sub: reinterpret_cast<MatchOr const*>(pattern)->patterns) {
                walk(sub, ctx);
            }
            break;
        default:
            break;
        }
        return 0;
    }

    // `mod`, `mod.C`, `mod.C.f`: the enclosing names come first, the module name included. The
    // name of the function being measured is pushed on `scope` before its body is walked, so a
    // function is named once.
    //
    // A lambda is a function of its own but it has no name of its own: python gives every lambda
    // of a scope the name of the scope (`<lambda>`), so the records of the lambdas of a function
    // are `f` and `f.<lambda>`, `mod.C.f` and `mod.C.f.<lambda>`.
    String qualified_name() const {
        String full;
        for (int i = 0; i < int(scope.size()); i++) {
            if (i > 0) {
                full = full + ".";
            }
            full = full + scope[i];
        }
        return full;
    }

    // the name pushed on the scope of a lambda: `<lambda>`. The qualified name is the scope joined
    // with dots, so a lambda of the module is `mod.<lambda>` and a lambda of the function `f` is
    // `mod.f.<lambda>`; a lambda of a lambda is `mod.f.<lambda>.<lambda>`
    String lambda_name() const { return String("<lambda>"); }

    void emit(int lineno) {
        FunctionComplexity record;
        record.name       = qualified_name();
        record.lineno     = lineno;
        record.complexity = points + 1;
        record.statements = statements;
        record.depth      = max_depth;
        record.rank       = complexity_rank(record.complexity);
        // the records come out in source order: a nested function is written when it ends, so
        // it is put at the line of its `def`, before the function that holds it
        int at = 0;
        while (at < int(out.size()) && out[at].lineno <= lineno) {
            at += 1;
        }
        out.insert(out.begin() + at, record);
    }

    // the function being measured: its own body, its own complexity. What the enclosing function
    // had counted is put back when the body is walked, so a nested `def` written between two
    // decisions does not lose the ones before it.
    //
    // The body of the function is walked at the depth of the block that holds it: a function of
    // the module is at depth 1, a method of a class of the module is at depth 2 (the body of the
    // class is a block), a nested function one deeper again
    ReturnType functiondef(FunctionDef const* self, int parser_depth) {
        Array<String> outer_scope = scope;
        scope.push_back(str(self->name));

        int outer_points     = points;
        int outer_statements = statements;
        int outer_depth      = max_depth;

        points     = 0;
        statements = 0;
        max_depth  = 0;
        walk(self->body, Ctx::block(parser_depth));

        emit(self->lineno);

        points         = outer_points;
        statements     = outer_statements;
        max_depth      = outer_depth;
        scope          = outer_scope;
        return 0;
    }

    // a decorated `def`: the decorators are expressions of the enclosing block, walked before
    // the body of the function is measured
    ReturnType functiondef_with_decorators(FunctionDef const* self, int parser_depth) {
        Ctx ctx = Ctx::block(parser_depth);
        for (Decorator const& deco: self->decorator_list) {
            exec(deco.expr, ctx.depth);
        }
        return functiondef(self, parser_depth);
    }

    ReturnType classdef(ClassDef const* self, int parser_depth) {
        Array<String> outer_scope = scope;
        scope.push_back(str(self->name));

        int outer_points     = points;
        int outer_statements = statements;
        int outer_depth      = max_depth;
        walk(self->body, Ctx::block(parser_depth));

        points         = outer_points;
        statements     = outer_statements;
        max_depth      = outer_depth;
        scope          = outer_scope;
        return 0;
    }

    // a lambda is a function of its own: it gets a record, base 1. Its body is an expression,
    // walked at the depth of the body of the function (there is no block of its own).
    //
    // A lambda has no name of its own: python gives every lambda of a scope the name of that
    // scope, so the lambdas of the module are `<lambda>` and the ones of the function `f` are
    // `f.<lambda>` (the scope of a lambda of a lambda is the one of the function that holds it)
    ReturnType lambda(Lambda const* self, int parser_depth) {
        Array<String> outer_scope = scope;
        scope.push_back(lambda_name());

        int outer_points     = points;
        int outer_statements = statements;
        int outer_depth      = max_depth;

        points     = 0;
        statements = 0;
        max_depth  = 0;
        // a lambda has no block of its own: its body is one expression, at the depth of the
        // body of the function that holds it
        exec(self->body, Ctx::block(parser_depth).depth);

        emit(self->lineno);

        points         = outer_points;
        statements     = outer_statements;
        max_depth      = outer_depth;
        scope          = outer_scope;
        return 0;
    }

    // the top level of the module: its statements are not part of any function
    ReturnType module(Module const* self, int parser_depth) { return walk(self->body, Ctx::block(parser_depth)); }

    ReturnType interactive(Interactive const* self, int parser_depth) {
        return walk(self->body, Ctx::block(parser_depth));
    }

    // `lython -c "x if y else z"`: an expression on its own, no function to measure
    ReturnType expression(Expression const* self, int parser_depth) {
        exec(self->body, 0);
        return 0;
    }

    // ---------------------------------------------------------------
    // the decision points
    // ---------------------------------------------------------------

    // an `elif` is an entry of `tests` / `bodies`, not a nested If; an `orelse` holding a single
    // `If` is one too (it is written at the depth of the `if` it belongs to and it is not a
    // statement of the body)
    ReturnType ifstmt(If const* self, int parser_depth) {
        Ctx   ctx   = Ctx::block(parser_depth);  // the block the `if` is in
        Ctx   inner = ctx.inner();  // the body of the `if` and of its `elif` / `else`
        points += 1 + int(self->tests.size());

        exec(self->test, ctx.depth);
        walk(self->body, inner);
        for (int i = 0; i < self->tests.size(); i++) {
            exec(self->tests[i], ctx.depth);
            walk(self->bodies[i], inner);
        }
        // the `else:` of an if is not a decision
        if (self->orelse.size() == 1 && self->orelse[0] != nullptr &&
            self->orelse[0]->kind == NodeKind::If) {
            exec(reinterpret_cast<If const*>(self->orelse[0]), ctx.depth);
        } else {
            walk(self->orelse, inner);
        }
        return 0;
    }

    ReturnType forstmt(For const* self, int parser_depth) {
        Ctx ctx   = Ctx::block(parser_depth);
        Ctx inner = ctx.inner();
        points += 1;
        exec(self->target, ctx.depth);
        exec(self->iter, ctx.depth);
        walk(self->body, inner);
        walk(self->orelse, inner);
        return 0;
    }

    ReturnType whilestmt(While const* self, int parser_depth) {
        Ctx ctx   = Ctx::block(parser_depth);
        Ctx inner = ctx.inner();
        points += 1;
        exec(self->test, ctx.depth);
        walk(self->body, inner);
        walk(self->orelse, inner);
        return 0;
    }

    // `try:` itself is not a decision, each handler is one
    ReturnType trystmt(Try const* self, int parser_depth) {
        Ctx ctx   = Ctx::block(parser_depth);
        Ctx inner = ctx.inner();
        points += int(self->handlers.size());

        walk(self->body, inner);
        for (ExceptHandler const& handler: self->handlers) {
            if (handler.type.has_value()) {
                exec(handler.type.value(), ctx.depth);
            }
            walk(handler.body, inner);
        }
        walk(self->orelse, inner);
        walk(self->finalbody, inner);
        return 0;
    }

    ReturnType match(Match const* self, int parser_depth) {
        Ctx ctx   = Ctx::block(parser_depth);
        Ctx inner = ctx.inner();
        exec(self->subject, ctx.depth);

        for (int i = 0; i < int(self->cases.size()); i++) {
            MatchCase const& kase = self->cases[i];
            // only a *final* wildcard is not a decision: a `case _:` written before another one
            // is a case that can be taken (python warns about the unreachable one, it is still
            // a decision)
            bool last = i + 1 == int(self->cases.size());
            if (!last || !wildcard(kase.pattern)) {
                points += 1;
            }
            if (kase.guard.has_value()) {
                points += 1;
                exec(kase.guard.value(), ctx.depth);
            }
            walk(kase.pattern, ctx);
            walk(kase.body, inner);
        }
        return 0;
    }

    // `a and b and c` is two decisions
    ReturnType boolop(BoolOp const* self, int parser_depth) {
        if (self->values.size() > 1) {
            points += int(self->values.size()) - 1;
        }
        return walk(self->values, Ctx{parser_depth});
    }

    ReturnType ifexp(IfExp const* self, int parser_depth) {
        points += 1;
        exec(self->test, parser_depth);
        exec(self->body, parser_depth);
        exec(self->orelse, parser_depth);
        return 0;
    }

    // radon counts an assert, mccabe does not; we follow radon
    ReturnType assertstmt(Assert const* self, int parser_depth) {
        points += 1;
        exec(self->test, parser_depth);
        if (self->msg.has_value()) {
            exec(self->msg.value(), parser_depth);
        }
        return 0;
    }

    // `async def` is a function of its own, like `def`
    ReturnType asyncfunctiondef(AsyncFunctionDef const* self, int parser_depth) {
        return functiondef(self, parser_depth);
    }

    ReturnType asyncfunctiondef_with_decorators(AsyncFunctionDef const* self, int parser_depth) {
        return functiondef_with_decorators(self, parser_depth);
    }

    // a `with` may raise, but it is not a decision (radon does not count it either);
    // `async with` is the same
    ReturnType asyncwith(AsyncWith const* self, int parser_depth) {
        return with(self, parser_depth);
    }

    ReturnType with(With const* self, int parser_depth) {
        Ctx ctx   = Ctx::block(parser_depth);
        Ctx inner = ctx.inner();
        for (WithItem const& item: self->items) {
            exec(item.context_expr, ctx.depth);
            if (item.optional_vars.has_value()) {
                exec(item.optional_vars.value(), ctx.depth);
            }
        }
        return walk(self->body, inner);
    }

    // one per `for` clause and one per `if` clause of a comprehension. The element of the
    // comprehension is walked once, at the depth of the comprehension: it is not part of any
    // clause (`[x if y else z for x in xs]`: the element is `x if y else z`, the clause is
    // `for x in xs`)
    ReturnType comprehension(Array<Comprehension> const& gens, ExprNode* elt, int parser_depth) {
        for (int i = 0; i < int(gens.size()); i++) {
            points += 1 + int(gens[i].ifs.size());
            walk(gens[i], Ctx{parser_depth});
        }
        if (elt != nullptr) {
            exec(elt, parser_depth);
        }
        return 0;
    }

    ReturnType listcomp(ListComp const* self, int parser_depth) {
        return comprehension(self->generators, self->elt, parser_depth);
    }

    ReturnType setcomp(SetComp const* self, int parser_depth) {
        return comprehension(self->generators, self->elt, parser_depth);
    }

    ReturnType generateexpr(GeneratorExp const* self, int parser_depth) {
        return comprehension(self->generators, self->elt, parser_depth);
    }

    ReturnType dictcomp(DictComp const* self, int parser_depth) {
        for (int i = 0; i < int(self->generators.size()); i++) {
            points += 1 + int(self->generators[i].ifs.size());
            walk(self->generators[i], Ctx{parser_depth});
        }
        exec(self->key, parser_depth);
        exec(self->value, parser_depth);
        return 0;
    }

    // the async forms of the nodes above: the same decision
    ReturnType asyncfor(AsyncFor const* self, int parser_depth) {
        return forstmt(self, parser_depth);
    }

    // `x = 1; y = 2` on one line: the parser flattens such a line into the statements of the
    // block it is in (`Parser::parse_body`), so the pass never sees an `Inline`; if one ever
    // reaches it, its statements are the statements of the block the line is in
    ReturnType inlinestmt(Inline const* self, int parser_depth) {
        Ctx ctx = Ctx::block(parser_depth);
        return walk(self->body, ctx);
    }

    // ---------------------------------------------------------------
    // the nodes that carry no decision of their own
    //
    // A node that carries no decision still carries expressions, and an expression of a function
    // is a decision when it holds one (`return a and b`, `x = 1 if c else 2`,
    // `f(lambda x: x and y)`, ...): every one of them walks its children. Only the leaves that
    // hold no expression at all (a constant, a name, an import) stop here.
    //
    // The list below declares one of these for every node of the AST that has no rule of its own
    // above, so that a node added later still compiles (its children are walked by the generic
    // body below once it is written). The nodes that do have a rule are left out; a node listed
    // twice is a compile error, which is what tells us to remove the stale entry.
    // ---------------------------------------------------------------

    // ---- the expressions that hold other expressions ----

    ReturnType namedexpr(NamedExpr const* self, int depth) {
        exec(self->target, depth);
        exec(self->value, depth);
        return 0;
    }
    ReturnType binop(BinOp const* self, int depth) {
        exec(self->left, depth);
        exec(self->right, depth);
        return 0;
    }
    ReturnType unaryop(UnaryOp const* self, int depth) {
        exec(self->operand, depth);
        return 0;
    }
    ReturnType dictexpr(DictExpr const* self, int depth) {
        walk(self->keys, Ctx{depth});
        walk(self->values, Ctx{depth});
        return 0;
    }
    ReturnType setexpr(SetExpr const* self, int depth) { return walk(self->elts, Ctx{depth}); }
    ReturnType await(Await const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType yield(Yield const* self, int depth) {
        if (self->value.has_value()) { exec(self->value.value(), depth); }
        return 0;
    }
    ReturnType yieldfrom(YieldFrom const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType compare(Compare const* self, int depth) {
        exec(self->left, depth);
        return walk(self->comparators, Ctx{depth});
    }
    ReturnType call(Call const* self, int depth) {
        exec(self->func, depth);
        walk(self->args, Ctx{depth});
        walk(self->varargs, Ctx{depth});
        for (Keyword const& kw: self->keywords) {
            exec(kw.value, depth);
        }
        return 0;
    }
    ReturnType joinedstr(JoinedStr const* self, int depth) {
        return walk(self->values, Ctx{depth});
    }
    ReturnType formattedvalue(FormattedValue const* self, int depth) {
        exec(self->value, depth);
        if (self->format_spec != nullptr) {
            exec(self->format_spec, depth);
        }
        return 0;
    }
    ReturnType attribute(Attribute const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType subscript(Subscript const* self, int depth) {
        exec(self->value, depth);
        exec(self->slice, depth);
        return 0;
    }
    ReturnType starred(Starred const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType listexpr(ListExpr const* self, int depth) { return walk(self->elts, Ctx{depth}); }
    ReturnType tupleexpr(TupleExpr const* self, int depth) { return walk(self->elts, Ctx{depth}); }
    ReturnType slice(Slice const* self, int depth) {
        if (self->lower.has_value()) { exec(self->lower.value(), depth); }
        if (self->upper.has_value()) { exec(self->upper.value(), depth); }
        if (self->step.has_value()) { exec(self->step.value(), depth); }
        return 0;
    }
    ReturnType xml(XML const* self, int depth) {
        for (Keyword const& attr: self->attributes) {
            exec(attr.value, depth);
        }
        return walk(self->children, Ctx{depth});
    }
    ReturnType placeholder(Placeholder const* self, int depth) {
        exec(self->expr, depth);
        return 0;
    }
    ReturnType arrow(Arrow const* self, int depth) {
        walk(self->args, Ctx{depth});
        exec(self->returns, depth);
        return 0;
    }
    ReturnType dicttype(DictType const* self, int depth) {
        exec(self->key, depth);
        exec(self->value, depth);
        return 0;
    }
    ReturnType arraytype(ArrayType const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType tupletype(TupleType const* self, int depth) {
        return walk(self->types, Ctx{depth});
    }
    ReturnType settype(SetType const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType functiontype(FunctionType const* self, int depth) {
        walk(self->argtypes, Ctx{depth});
        exec(self->returns, depth);
        return 0;
    }
    ReturnType exported(Exported const* self, int depth) { return 0; }

    // ---- the statements that hold expressions ----

    ReturnType returnstmt(Return const* self, int depth) {
        if (self->value.has_value()) { exec(self->value.value(), depth); }
        return 0;
    }
    ReturnType deletestmt(Delete const* self, int depth) {
        return walk(self->targets, Ctx{depth});
    }
    ReturnType assign(Assign const* self, int depth) {
        walk(self->targets, Ctx{depth});
        exec(self->value, depth);
        return 0;
    }
    ReturnType augassign(AugAssign const* self, int depth) {
        exec(self->target, depth);
        exec(self->value, depth);
        return 0;
    }
    ReturnType annassign(AnnAssign const* self, int depth) {
        exec(self->target, depth);
        exec(self->annotation, depth);
        if (self->value.has_value()) { exec(self->value.value(), depth); }
        return 0;
    }
    ReturnType raise(Raise const* self, int depth) {
        if (self->exc.has_value()) { exec(self->exc.value(), depth); }
        if (self->cause.has_value()) { exec(self->cause.value(), depth); }
        return 0;
    }
    ReturnType exprstmt(Expr const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType typealias(TypeAlias const* self, int depth) {
        exec(self->value, depth);
        return 0;
    }
    ReturnType import(Import const* self, int depth) { return 0; }
    ReturnType importfrom(ImportFrom const* self, int depth) { return 0; }
    ReturnType global(Global const* self, int depth) { return 0; }
    ReturnType nonlocal(Nonlocal const* self, int depth) { return 0; }
    ReturnType pass(Pass const* self, int depth) { return 0; }
    ReturnType breakstmt(Break const* self, int depth) { return 0; }
    ReturnType continuestmt(Continue const* self, int depth) { return 0; }

    // ---- the leaves: they hold no expression ----

    ReturnType constant(Constant const* self, int depth) { return 0; }
    ReturnType name(Name const* self, int depth) { return 0; }
    ReturnType builtintype(BuiltinType const* self, int depth) { return 0; }
    ReturnType classtype(ClassType const* self, int depth) { return 0; }
    ReturnType comment(Comment const* self, int depth) { return 0; }

    // ---- the patterns: the expressions of a pattern are walked by `walk(Pattern const&)` ----

    ReturnType matchvalue(MatchValue const* self, int depth) { return 0; }
    ReturnType matchsingleton(MatchSingleton const* self, int depth) { return 0; }
    ReturnType matchsequence(MatchSequence const* self, int depth) { return 0; }
    ReturnType matchmapping(MatchMapping const* self, int depth) { return 0; }
    ReturnType matchclass(MatchClass const* self, int depth) { return 0; }
    ReturnType matchstar(MatchStar const* self, int depth) { return 0; }
    ReturnType matchas(MatchAs const* self, int depth) { return 0; }
    ReturnType matchor(MatchOr const* self, int depth) { return 0; }
};

#undef ReturnType

}  // namespace complexity

namespace lython {

Array<FunctionComplexity> function_complexity(Module const* mod, String const& file) {
    if (mod == nullptr) {
        return Array<FunctionComplexity>();
    }
    // the module is the first name of every function of the file: `mod.C.f`. The module name is
    // the last component of the path without its extension (`lib/copy.py` -> `copy`,
    // `tests/cases/complexity/complexity.py` -> `complexity`); a path with no extension keeps
    // its last component
    String stem(file);
    auto   slash = file.find_last_of("/\\");
    auto   start = slash == String::npos ? 0 : slash + 1;
    auto   dot   = file.find_last_of('.');
    if (dot != String::npos && dot > start) {
        stem = String(file.substr(start, dot - start));
    } else if (start > 0) {
        stem = String(file.substr(start));
    }
    complexity::Complexity pass;
    if (!stem.empty()) {
        pass.scope.push_back(stem);
    }
    pass.exec(mod, 0);
    for (FunctionComplexity& record: pass.out) {
        record.file = file;
    }
    return pass.out;
}

}  // namespace lython