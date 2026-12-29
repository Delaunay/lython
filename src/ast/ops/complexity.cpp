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

    // `Module`, `Pattern`, `ExprNode` and `StmtNode` are not node kinds of the AST: the
    // generated `exec` overloads for them would never be reached (a `Module` node dispatches
    // on its kind, `NodeKind::Module`, to `module()`). Declaring them here would shadow the
    // dispatch and leave the pass with nothing to walk.

    // the statements of a block: one statement per element, one nesting level deeper than the
    // block itself (a statement of the body is at depth 1)
    ReturnType walk(Array<StmtNode*> const& body, int level) {
        for (StmtNode* stmt: body) {
            if (stmt == nullptr) {
                continue;
            }
            statements += 1;
            if (level > depth) {
                depth = level;
            }
            exec(stmt, level);
        }
        return 0;
    }

    // the expressions of a comprehension clause: its target, its iterable and its conditions
    // (the target is a name, the iterable and the conditions are expressions)
    ReturnType walk(Comprehension const& gen, int depth) {
        exec(gen.target, depth);
        exec(gen.iter, depth);
        for (ExprNode* condition: gen.ifs) {
            exec(condition, depth);
        }
        return 0;
    }

    ReturnType walk(Array<ExprNode*> const& elts, int depth) {
        for (ExprNode* elt: elts) {
            exec(elt, depth);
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
        out.push_back(record);
    }

    // the function being measured: its own body, its own complexity
    ReturnType functiondef(FunctionDef const* self, int depth) {
        Array<String> outer = scope;
        scope.push_back(str(self->name));

        points     = 0;
        statements = 0;
        depth      = 0;
        walk(self->body, 1);

        emit(self->lineno);

        scope = outer;
        return 0;
    }

    ReturnType classdef(ClassDef const* self, int depth) {
        Array<String> outer = scope;
        scope.push_back(str(self->name));

        walk(self->body, 1);

        scope = outer;
        return 0;
    }

    // a lambda is a function of its own: it gets a record, base 1
    ReturnType lambda(Lambda const* self, int depth) {
        Array<String> outer = scope;
        scope.push_back(String("<lambda>"));

        points     = 0;
        statements = 0;
        depth      = 0;
        exec(self->body, depth);

        emit(self->lineno);

        scope = outer;
        return 0;
    }

    // the top level of the module: its statements are not part of any function
    ReturnType module(Module const* self, int depth) { return walk(self->body, 1); }

    ReturnType interactive(Interactive const* self, int depth) { return walk(self->body, 1); }

    // ---------------------------------------------------------------
    // the decision points
    // ---------------------------------------------------------------

    // an `elif` is an entry of `tests` / `bodies`, not a nested If
    ReturnType ifstmt(If const* self, int depth) {
        points += 1 + int(self->tests.size());

        exec(self->test, depth);
        walk(self->body, depth + 1);
        for (int i = 0; i < self->tests.size(); i++) {
            exec(self->tests[i], depth);
            walk(self->bodies[i], depth + 1);
        }
        // the `else:` of an if is not a decision
        walk(self->orelse, depth + 1);
        return 0;
    }

    ReturnType forstmt(For const* self, int depth) {
        points += 1;
        exec(self->target, depth);
        exec(self->iter, depth);
        walk(self->body, depth + 1);
        walk(self->orelse, depth + 1);
        return 0;
    }

    ReturnType whilestmt(While const* self, int depth) {
        points += 1;
        exec(self->test, depth);
        walk(self->body, depth + 1);
        walk(self->orelse, depth + 1);
        return 0;
    }

    // `try:` itself is not a decision, each handler is one
    ReturnType trystmt(Try const* self, int depth) {
        points += int(self->handlers.size());

        walk(self->body, depth + 1);
        for (ExceptHandler const& handler: self->handlers) {
            if (handler.type.has_value()) {
                exec(handler.type.value(), depth);
            }
            walk(handler.body, depth + 1);
        }
        walk(self->orelse, depth + 1);
        walk(self->finalbody, depth + 1);
        return 0;
    }

    ReturnType match(Match const* self, int depth) {
        exec(self->subject, depth);

        for (MatchCase const& kase: self->cases) {
            if (!wildcard(kase.pattern)) {
                points += 1;
            }
            if (kase.guard.has_value()) {
                points += 1;
                exec(kase.guard.value(), depth);
            }
            exec(kase.pattern, depth);
            walk(kase.body, depth + 1);
        }
        return 0;
    }

    // `a and b and c` is two decisions
    ReturnType boolop(BoolOp const* self, int depth) {
        if (self->values.size() > 1) {
            points += int(self->values.size()) - 1;
        }
        return walk(self->values, depth);
    }

    ReturnType ifexp(IfExp const* self, int depth) {
        points += 1;
        exec(self->test, depth);
        exec(self->body, depth);
        exec(self->orelse, depth);
        return 0;
    }

    // radon counts an assert, mccabe does not; we follow radon
    ReturnType assertstmt(Assert const* self, int depth) {
        points += 1;
        exec(self->test, depth);
        if (self->msg.has_value()) {
            exec(self->msg.value(), depth);
        }
        return 0;
    }

    // `async def` is a function of its own, like `def`
    ReturnType asyncfunctiondef(AsyncFunctionDef const* self, int depth) {
        return functiondef(self, depth);
    }

    // a `with` may raise, but it is not a decision (radon does not count it either);
    // `async with` is the same
    ReturnType asyncwith(AsyncWith const* self, int depth) {
        return with(self, depth);
    }

    ReturnType with(With const* self, int depth) {
        for (WithItem const& item: self->items) {
            exec(item.context_expr, depth);
            if (item.optional_vars.has_value()) {
                exec(item.optional_vars.value(), depth);
            }
        }
        return walk(self->body, depth + 1);
    }

    // one per `for` clause and one per `if` clause of a comprehension
    ReturnType comprehension(Array<Comprehension> const& gens, ExprNode* elt, int depth) {
        for (Comprehension const& gen: gens) {
            points += 1 + int(gen.ifs.size());
            walk(gen, depth);
        }
        exec(elt, depth);
        return 0;
    }

    ReturnType listcomp(ListComp const* self, int depth) {
        return comprehension(self->generators, self->elt, depth);
    }

    ReturnType setcomp(SetComp const* self, int depth) {
        return comprehension(self->generators, self->elt, depth);
    }

    ReturnType generateexpr(GeneratorExp const* self, int depth) {
        return comprehension(self->generators, self->elt, depth);
    }

    ReturnType dictcomp(DictComp const* self, int depth) {
        for (Comprehension const& gen: self->generators) {
            points += 1 + int(gen.ifs.size());
            walk(gen, depth);
        }
        exec(self->key, depth);
        exec(self->value, depth);
        return 0;
    }

    ReturnType invalidstmt(InvalidStatement const* self, int depth) { return 0; }
    // the async forms of the nodes above: the same decision
    ReturnType asyncfor(AsyncFor const* self, int depth) { return forstmt(self, depth); }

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
    ReturnType inlinestmt(Inline const* self, int depth) { return 0; }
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