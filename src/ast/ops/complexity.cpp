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
    using Super = BaseVisitor<Complexity, true, ComplexityTrait>;

    // the records, in source order
    Array<FunctionComplexity> out;

    // the enclosing names, outermost first: a `Class`, a `f`; a lambda is `<lambda>`
    Array<String> scope;

    // the function being measured
    int points     = 0;  // the decision points of the body
    int statements = 0;  // the statements of the body
    int depth      = 0;  // the maximum nesting depth of the body

    // The second argument of a visitor method is the *nesting of the block the node is in*
    // (the `Ctx` below), not the recursion depth of the visitor: the base visitor forwards its
    // arguments to the method it dispatches to, so the same int reaches every nested method.
    struct Ctx {
        // the statements of the body of a block are at depth 1
        int depth = 1;
    };

    // the statements of a block: one statement per element, at the depth of the block's body
    ReturnType walk(Array<StmtNode*> const& body, Ctx const& ctx) {
        int level = ctx.depth;
        std::fprintf(stderr, "  WALK IN %p size %zu [%p %p %p]\n", (void*)body.data(), body.size(),
                     body.size() > 0 ? (void*)body[0] : nullptr,
                     body.size() > 1 ? (void*)body[1] : nullptr,
                     body.size() > 2 ? (void*)body[2] : nullptr);
        for (size_t i = 0; i < body.size(); i++) {
            std::fprintf(stderr, "    walk[%zu] %p kind %d\n", i, (void*)body[i],
                         int(body[i] ? body[i]->kind : NodeKind::Invalid));
            if (body[i]->kind == NodeKind::FunctionDef) {
                auto const* f = reinterpret_cast<FunctionDef const*>(body[i]);
                std::fprintf(stderr, "      fn %s body %p size %zu\n", str(f->name).data(),
                             (void*)f->body.data(), f->body.size());
                for (size_t j = 0; j < f->body.size(); j++)
                    std::fprintf(stderr, "        [%zu] %p kind %d\n", j, (void*)f->body[j],
                                 int(f->body[j] ? f->body[j]->kind : NodeKind::Invalid));
            }
        }
        for (StmtNode* stmt: body) {
            if (stmt == nullptr) {
                continue;
            }
            statements += 1;
            if (level > depth) {
                depth = level;
            }
            exec(stmt, level);
            std::fprintf(stderr, "WALK %d level %d depth %d | %s\n", int(stmt->kind), level, depth,
                         scope.empty() ? "" : scope.back().data());
            if (stmt->kind == NodeKind::ClassDef) {
                auto const* c = reinterpret_cast<ClassDef const*>(stmt);
                std::fprintf(stderr, "  CLASS %p\n", (void*)c);
                for (size_t i = 0; i < c->body.size(); i++) {
                    auto const* m = reinterpret_cast<FunctionDef const*>(c->body[i]);
                    std::fprintf(stderr, "    [%zu] %p %s\n", i, (void*)c->body[i],
                                 str(m->name).data());
                    for (size_t j = 0; j < m->body.size(); j++)
                        std::fprintf(stderr, "       [%zu] %p\n", j, (void*)m->body[j]);
                }
            }
            if (stmt->kind == NodeKind::FunctionDef) {
                auto const* f = reinterpret_cast<FunctionDef const*>(stmt);
                std::fprintf(stderr, "  DEF %p %s\n", (void*)f, str(f->name).data());
                for (size_t i = 0; i < f->body.size(); i++)
                    std::fprintf(stderr, "    [%zu] %p\n", i, (void*)f->body[i]);
            }
            if (stmt->kind == NodeKind::ClassDef) {
                std::fprintf(stderr, "  CLASS WALK %p\n", (void*)stmt);
            }
        }
        return 0;
    }

    // the expressions of a comprehension clause: its target, its iterable and its conditions
    // (the target is a name, the iterable and the conditions are expressions)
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

    // `f`, `C.f`, `mod.C.f`: the enclosing names come first. `scope` holds the name of the
    // function being measured too, so a function is not named twice.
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

    void emit(int lineno) {
        FunctionComplexity record;
        record.name       = qualified_name();
        record.lineno     = lineno;
        record.complexity = points + 1;
        record.statements = statements;
        record.depth      = depth;
        record.rank       = complexity_rank(record.complexity);
        // the records come out in source order: a nested function is written when it ends, so
        // it is put at the line of its `def`, before the function that holds it
        int at = 0;
        while (at < int(out.size()) && out[at].lineno <= lineno) {
            at += 1;
        }
        out.insert(out.begin() + at, record);
    }

    // the function being measured: its own body, its own complexity
    ReturnType functiondef(FunctionDef const* self, int parser_depth) {
        Array<String> outer = scope;
        scope.push_back(str(self->name));

        points     = 0;
        statements = 0;
        depth      = 0;
        walk(self->body, Ctx{});

        emit(self->lineno);

        scope = outer;
        return 0;
    }

    ReturnType classdef(ClassDef const* self, int parser_depth) {
        std::fprintf(stderr, "  CLASSDEF %p name %s\n", (void*)self, str(self->name).data());
        std::fprintf(stderr, "  CLASSDEF body %p size %zu\n", (void*)self->body.data(),
                     self->body.size());
        for (size_t i = 0; i < self->body.size(); i++) {
            auto const* m = reinterpret_cast<FunctionDef const*>(self->body[i]);
            std::fprintf(stderr, "    [%zu] %p %s body %p size %zu\n", i, (void*)self->body[i],
                         str(m->name).data(), (void*)m->body.data(), m->body.size());
            for (size_t j = 0; j < m->body.size(); j++)
                std::fprintf(stderr, "       [%zu] %p kind %d\n", j, (void*)m->body[j],
                             int(m->body[j] ? m->body[j]->kind : NodeKind::Invalid));
        }
        Array<String> outer = scope;
        scope.push_back(str(self->name));
        walk(self->body, Ctx{});

        scope = outer;
        return 0;
    }

    // a lambda is a function of its own: it gets a record, base 1
    ReturnType lambda(Lambda const* self, int parser_depth) {
        Array<String> outer = scope;
        scope.push_back(String("<lambda>"));

        points     = 0;
        statements = 0;
        depth      = 0;
        exec(self->body, Ctx{}.depth);

        emit(self->lineno);

        scope = outer;
        return 0;
    }

    // the top level of the module: its statements are not part of any function
    ReturnType module(Module const* self, int parser_depth) { return walk(self->body, Ctx{}); }

    ReturnType interactive(Interactive const* self, int parser_depth) {
        return walk(self->body, Ctx{});
    }

    // ---------------------------------------------------------------
    // the decision points
    // ---------------------------------------------------------------

    // an `elif` is an entry of `tests` / `bodies`, not a nested If
    ReturnType ifstmt(If const* self, int parser_depth) {
        Ctx ctx;  // the block the `if` is in
        points += 1 + int(self->tests.size());

        exec(self->test, ctx.depth);
        walk(self->body, ctx);
        for (int i = 0; i < self->tests.size(); i++) {
            exec(self->tests[i], ctx.depth);
            walk(self->bodies[i], ctx);
        }
        // the `else:` of an if is not a decision
        walk(self->orelse, ctx);
        return 0;
    }

    ReturnType forstmt(For const* self, int parser_depth) {
        Ctx ctx;
        points += 1;
        exec(self->target, ctx.depth);
        exec(self->iter, ctx.depth);
        walk(self->body, ctx);
        walk(self->orelse, ctx);
        return 0;
    }

    ReturnType whilestmt(While const* self, int parser_depth) {
        Ctx ctx;
        points += 1;
        exec(self->test, ctx.depth);
        walk(self->body, ctx);
        walk(self->orelse, ctx);
        return 0;
    }

    // `try:` itself is not a decision, each handler is one
    ReturnType trystmt(Try const* self, int parser_depth) {
        Ctx ctx;
        points += int(self->handlers.size());

        walk(self->body, ctx);
        for (ExceptHandler const& handler: self->handlers) {
            if (handler.type.has_value()) {
                exec(handler.type.value(), ctx.depth);
            }
            walk(handler.body, ctx);
        }
        walk(self->orelse, ctx);
        walk(self->finalbody, ctx);
        return 0;
    }

    ReturnType match(Match const* self, int parser_depth) {
        Ctx ctx;
        exec(self->subject, ctx.depth);

        for (MatchCase const& kase: self->cases) {
            if (!wildcard(kase.pattern)) {
                points += 1;
            }
            if (kase.guard.has_value()) {
                points += 1;
                exec(kase.guard.value(), ctx.depth);
            }
            exec(kase.pattern, ctx.depth);
            walk(kase.body, ctx);
        }
        return 0;
    }

    // `a and b and c` is two decisions
    ReturnType boolop(BoolOp const* self, int parser_depth) {
        if (self->values.size() > 1) {
            points += int(self->values.size()) - 1;
        }
        return walk(self->values, Ctx{});
    }

    ReturnType ifexp(IfExp const* self, int parser_depth) {
        points += 1;
        exec(self->test, 0);
        exec(self->body, 0);
        exec(self->orelse, 0);
        return 0;
    }

    // radon counts an assert, mccabe does not; we follow radon
    ReturnType assertstmt(Assert const* self, int parser_depth) {
        points += 1;
        exec(self->test, 0);
        if (self->msg.has_value()) {
            exec(self->msg.value(), 0);
        }
        return 0;
    }

    // `async def` is a function of its own, like `def`
    ReturnType asyncfunctiondef(AsyncFunctionDef const* self, int parser_depth) {
        return functiondef(self, parser_depth);
    }

    // a `with` may raise, but it is not a decision (radon does not count it either);
    // `async with` is the same
    ReturnType asyncwith(AsyncWith const* self, int parser_depth) {
        return with(self, parser_depth);
    }

    ReturnType with(With const* self, int parser_depth) {
        Ctx ctx;
        for (WithItem const& item: self->items) {
            exec(item.context_expr, ctx.depth);
            if (item.optional_vars.has_value()) {
                exec(item.optional_vars.value(), ctx.depth);
            }
        }
        return walk(self->body, ctx);
    }

    // one per `for` clause and one per `if` clause of a comprehension
    ReturnType comprehension(Array<Comprehension> const& gens, ExprNode* elt, int parser_depth) {
        for (Comprehension const& gen: gens) {
            points += 1 + int(gen.ifs.size());
            walk(gen, Ctx{});
        }
        exec(elt, 0);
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
        for (Comprehension const& gen: self->generators) {
            points += 1 + int(gen.ifs.size());
            walk(gen, Ctx{});
        }
        exec(self->key, 0);
        exec(self->value, 0);
        return 0;
    }

    ReturnType invalidstmt(InvalidStatement const* self, int parser_depth) { return 0; }
    // the async forms of the nodes above: the same decision
    ReturnType asyncfor(AsyncFor const* self, int parser_depth) {
        return forstmt(self, parser_depth);
    }

    // `x = 1; y = 2` on one line: the statements of the line are the statements of the block
    // the line is in (they are not one level deeper), each of them counted and walked
    ReturnType inlinestmt(Inline const* self, int parser_depth) {
        Ctx ctx;
        return walk(self->body, ctx);
    }

    // ---------------------------------------------------------------
    // the nodes that carry no decision: every one of them returns 0
    //
    // The list below declares one of these for every node of the AST that has no rule of its
    // own above, so that a node added later still compiles (it is only measured once a rule is
    // written for it). The nodes that do have a rule are left out; a node listed twice is a
    // compile error, which is what tells us to remove the stale entry.
    // ---------------------------------------------------------------

    ReturnType exported(Exported const* self, int depth) { return 0; }
    ReturnType namedexpr(NamedExpr const* self, int depth) { return 0; }
    ReturnType binop(BinOp const* self, int depth) { return 0; }
    ReturnType unaryop(UnaryOp const* self, int depth) { return 0; }
    ReturnType dictexpr(DictExpr const* self, int depth) { return 0; }
    ReturnType setexpr(SetExpr const* self, int depth) { return 0; }
    ReturnType await(Await const* self, int depth) { return 0; }
    ReturnType yield(Yield const* self, int depth) { return 0; }
    ReturnType yieldfrom(YieldFrom const* self, int depth) { return 0; }
    ReturnType compare(Compare const* self, int depth) { return 0; }
    ReturnType call(Call const* self, int depth) { return 0; }
    ReturnType joinedstr(JoinedStr const* self, int depth) { return 0; }
    ReturnType formattedvalue(FormattedValue const* self, int depth) { return 0; }
    ReturnType constant(Constant const* self, int depth) { return 0; }
    ReturnType placeholder(Placeholder const* self, int depth) { return 0; }
    ReturnType attribute(Attribute const* self, int depth) { return 0; }
    ReturnType subscript(Subscript const* self, int depth) { return 0; }
    ReturnType starred(Starred const* self, int depth) { return 0; }
    ReturnType name(Name const* self, int depth) { return 0; }
    ReturnType listexpr(ListExpr const* self, int depth) { return 0; }
    ReturnType tupleexpr(TupleExpr const* self, int depth) { return 0; }
    ReturnType slice(Slice const* self, int depth) { return 0; }
    ReturnType dicttype(DictType const* self, int depth) { return 0; }
    ReturnType arraytype(ArrayType const* self, int depth) { return 0; }
    ReturnType tupletype(TupleType const* self, int depth) { return 0; }
    ReturnType arrow(Arrow const* self, int depth) { return 0; }
    ReturnType classtype(ClassType const* self, int depth) { return 0; }
    ReturnType settype(SetType const* self, int depth) { return 0; }
    ReturnType builtintype(BuiltinType const* self, int depth) { return 0; }
    ReturnType comment(Comment const* self, int depth) { return 0; }
    ReturnType xml(XML const* self, int depth) { return 0; }
    ReturnType expression(Expression const* self, int depth) { return 0; }
    ReturnType functiontype(FunctionType const* self, int depth) { return 0; }
    ReturnType returnstmt(Return const* self, int depth) { return 0; }
    ReturnType deletestmt(Delete const* self, int depth) { return 0; }
    ReturnType assign(Assign const* self, int depth) { return 0; }
    ReturnType augassign(AugAssign const* self, int depth) { return 0; }
    ReturnType annassign(AnnAssign const* self, int depth) { return 0; }
    ReturnType raise(Raise const* self, int depth) { return 0; }
    ReturnType import(Import const* self, int depth) { return 0; }
    ReturnType importfrom(ImportFrom const* self, int depth) { return 0; }
    ReturnType global(Global const* self, int depth) { return 0; }
    ReturnType nonlocal(Nonlocal const* self, int depth) { return 0; }
    ReturnType exprstmt(Expr const* self, int depth) { return 0; }
    ReturnType pass(Pass const* self, int depth) { return 0; }
    ReturnType breakstmt(Break const* self, int depth) { return 0; }
    ReturnType continuestmt(Continue const* self, int depth) { return 0; }
    ReturnType typealias(TypeAlias const* self, int depth) { return 0; }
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
    complexity::Complexity pass;
    pass.exec(mod, 0);
    for (FunctionComplexity& record: pass.out) {
        record.file = file;
    }
    return pass.out;
}

}  // namespace lython