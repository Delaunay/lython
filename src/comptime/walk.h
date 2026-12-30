#pragma once

// A walk over the tree that can replace the expressions in place (the passes of comptime/).
//
// The type level expressions are not visited (annotations, return types, class bases and
// keywords, exception handler types, type parameters, the value of a type alias, match
// patterns): they are evaluated by sema, the lowering copies them as they are, and with
// `from __future__ import annotations` an annotation is its source text.

#include "ast/nodes.h"
#include "utilities/recursion.h"

namespace lython {
namespace comptime {

struct Walk {
    virtual ~Walk() = default;

    // The postfix chains (`x.a.b...`, `f(1)(2)`, `s[0][1]`) are walked by a loop (children,
    // target_loads): a chain is as many nodes deep as the input is long and the C stack must not
    // be the limit of the pass (utilities/recursion.h). A walk that overrides expr() and calls
    // `children` on the operands of a chain then checks the stack with this: it is the check of
    // the one frame it is called from, for the whole chain
    void check_chain() const { check_recursion(); }

    // an expression slot, the default visits its children
    virtual void expr(ExprNode*& slot) { children(slot); }
    // a target slot (assigned, deleted, iterated into, `as`, :=): the names it binds and the
    // loads of its attributes and subscripts. Told apart by its position in the tree, not by
    // the context of its nodes (sema sets them, the parser does not always)
    virtual void target(ExprNode*& slot) { expr(slot); }
    // the loads of a target: the objects of its attributes and subscripts, the indices
    void target_loads(ExprNode* e) {
        switch (e == nullptr ? NodeKind::Invalid : e->kind) {
        case NodeKind::TupleExpr:
            for (ExprNode*& elt: cast<TupleExpr>(e)->elts) {
                target(elt);
            }
            break;
        case NodeKind::ListExpr:
            for (ExprNode*& elt: cast<ListExpr>(e)->elts) {
                target(elt);
            }
            break;
        case NodeKind::Starred: target(cast<Starred>(e)->value); break;
        // the loads of a chain: its base and the indices of its subscripts, by a loop
        case NodeKind::Attribute: {
            Array<Attribute*> chain;
            Attribute*        head = cast<Attribute>(e);
            ExprNode*         base = nullptr;
            split_chain<Attribute, ExprNode*>(head, chain, base);
            expr(base);
            break;
        }
        case NodeKind::Subscript: {
            Array<Subscript*> chain;
            Subscript*        head = cast<Subscript>(e);
            ExprNode*         base = nullptr;
            split_chain<Subscript, ExprNode*>(head, chain, base);
            expr(base);
            for (Subscript* n: chain) {
                expr(n->slice);
            }
            break;
        }
        default: break;
        }
    }
    virtual void stmt(StmtNode* stmt) { stmt_children(stmt); }
    // a + b + c + ...: the binary operation `slot` is the left operand of a binary operation.
    // A walk whose expr() on a binary operation only does something to the node then visits
    // its children does that here and returns true: children() then visits the operands of
    // the chain by a loop (a sum of thousands of terms does not recurse once per term). False
    // (the default): children() calls expr() on it
    virtual bool enter_operation(ExprNode*& slot) { return false; }
    virtual void body(Array<StmtNode*>& stmts) {
        for (StmtNode* s: stmts) {
            stmt(s);
        }
    }
    // a name bound by something else than a Name expression (def, class, import, parameter,
    // except ... as, match capture, global / nonlocal: `declared`)
    virtual void bind(StringRef const& name, bool declared) {}
    // a function / lambda / class body starts (scope_end when it is done)
    virtual void scope_begin(Node* node) {}
    virtual void scope_end(Node* node) {}

    void opt(Optional<ExprNode*>& slot) {
        if (slot.has_value() && slot.value() != nullptr) {
            expr(slot.value());
        }
    }
    void exprs(Array<ExprNode*>& slots) {
        for (ExprNode*& e: slots) {
            if (e != nullptr) {
                expr(e);
            }
        }
    }

    void arguments(Arguments& args) {
        exprs(args.defaults);
        exprs(args.kw_defaults);
    }
    void parameters(Arguments& args) {
        for (Arg& a: args.posonlyargs) {
            bind(a.arg, false);
        }
        for (Arg& a: args.args) {
            bind(a.arg, false);
        }
        if (args.vararg.has_value()) {
            bind(args.vararg.value().arg, false);
        }
        for (Arg& a: args.kwonlyargs) {
            bind(a.arg, false);
        }
        if (args.kwarg.has_value()) {
            bind(args.kwarg.value().arg, false);
        }
    }

    void generators(Array<Comprehension>& gens) {
        for (Comprehension& gen: gens) {
            expr(gen.iter);
            target(gen.target);
            exprs(gen.ifs);
        }
    }

    void pattern(Pattern* pat) {
        if (pat == nullptr) {
            return;
        }
        switch (pat->kind) {
        case NodeKind::MatchSequence:
            for (Pattern* p: cast<MatchSequence>(pat)->patterns) {
                pattern(p);
            }
            break;
        case NodeKind::MatchMapping: {
            MatchMapping* m = cast<MatchMapping>(pat);
            for (Pattern* p: m->patterns) {
                pattern(p);
            }
            if (m->rest.has_value()) {
                bind(m->rest.value(), false);
            }
            break;
        }
        case NodeKind::MatchClass: {
            MatchClass* m = cast<MatchClass>(pat);
            for (Pattern* p: m->patterns) {
                pattern(p);
            }
            for (Pattern* p: m->kwd_patterns) {
                pattern(p);
            }
            break;
        }
        case NodeKind::MatchStar: {
            MatchStar* m = cast<MatchStar>(pat);
            if (m->name.has_value()) {
                bind(m->name.value(), false);
            }
            break;
        }
        case NodeKind::MatchAs: {
            MatchAs* m = cast<MatchAs>(pat);
            if (m->pattern.has_value()) {
                pattern(m->pattern.value());
            }
            if (m->name.has_value()) {
                bind(m->name.value(), false);
            }
            break;
        }
        case NodeKind::MatchOr:
            for (Pattern* p: cast<MatchOr>(pat)->patterns) {
                pattern(p);
            }
            break;
        default: break;
        }
    }

    void children(ExprNode* e) {
        if (e == nullptr) {
            return;
        }
        switch (e->kind) {
        case NodeKind::BoolOp: exprs(cast<BoolOp>(e)->values); break;
        case NodeKind::NamedExpr:
            expr(cast<NamedExpr>(e)->value);
            target(cast<NamedExpr>(e)->target);
            break;
        case NodeKind::BinOp: {
            Array<BinOp*> chain;
            chain.push_back(cast<BinOp>(e));
            while (cast<BinOp>(chain[chain.size() - 1]->left) != nullptr &&
                   enter_operation(chain[chain.size() - 1]->left)) {
                chain.push_back(cast<BinOp>(chain[chain.size() - 1]->left));
            }
            expr(chain[chain.size() - 1]->left);
            for (int i = int(chain.size()) - 1; i >= 0; i--) {
                expr(chain[i]->right);
            }
            break;
        }
        case NodeKind::UnaryOp: expr(cast<UnaryOp>(e)->operand); break;
        case NodeKind::Lambda: {
            Lambda* n = cast<Lambda>(e);
            arguments(n->args);
            scope_begin(n);
            parameters(n->args);
            expr(n->body);
            scope_end(n);
            break;
        }
        case NodeKind::IfExp:
            expr(cast<IfExp>(e)->test);
            expr(cast<IfExp>(e)->body);
            expr(cast<IfExp>(e)->orelse);
            break;
        case NodeKind::DictExpr:
            exprs(cast<DictExpr>(e)->keys);
            exprs(cast<DictExpr>(e)->values);
            break;
        case NodeKind::SetExpr: exprs(cast<SetExpr>(e)->elts); break;
        case NodeKind::ListComp:
            generators(cast<ListComp>(e)->generators);
            expr(cast<ListComp>(e)->elt);
            break;
        case NodeKind::GeneratorExp:
            generators(cast<GeneratorExp>(e)->generators);
            expr(cast<GeneratorExp>(e)->elt);
            break;
        case NodeKind::SetComp:
            generators(cast<SetComp>(e)->generators);
            expr(cast<SetComp>(e)->elt);
            break;
        case NodeKind::DictComp:
            generators(cast<DictComp>(e)->generators);
            expr(cast<DictComp>(e)->key);
            expr(cast<DictComp>(e)->value);
            break;
        case NodeKind::Await: expr(cast<Await>(e)->value); break;
        case NodeKind::Yield: opt(cast<Yield>(e)->value); break;
        case NodeKind::YieldFrom: expr(cast<YieldFrom>(e)->value); break;
        case NodeKind::Compare:
            expr(cast<Compare>(e)->left);
            exprs(cast<Compare>(e)->comparators);
            break;
        case NodeKind::Call: {
            // f(1)(2)(3), x.a(1).b: the suffixes of the chain are visited by a loop (the base
            // is the operand of its innermost node), a chain of thousands of calls does not
            // recurse once per call
            Array<Call*> chain;
            Call*        head = cast<Call>(e);
            ExprNode*    base = nullptr;
            split_chain<Call, ExprNode*>(head, chain, base);
            expr(base);
            for (Call* n: chain) {
                exprs(n->args);
                for (Keyword& kw: n->keywords) {
                    expr(kw.value);
                }
                exprs(n->varargs);
            }
            break;
        }
        case NodeKind::JoinedStr:
            for (ExprNode*& value: cast<JoinedStr>(e)->values) {
                if (FormattedValue* fv = cast<FormattedValue>(value)) {
                    formatted(fv);
                } else {
                    expr(value);
                }
            }
            break;
        case NodeKind::FormattedValue: formatted(cast<FormattedValue>(e)); break;
        // x.a.b.c and x[i][j]: the suffixes of the chain are visited by a loop, the base is the
        // operand of the innermost node
        case NodeKind::Attribute: {
            Array<Attribute*> chain;
            Attribute*        head = cast<Attribute>(e);
            ExprNode*         base = nullptr;
            split_chain<Attribute, ExprNode*>(head, chain, base);
            expr(base);
            break;
        }
        case NodeKind::Subscript: {
            Array<Subscript*> chain;
            Subscript*        head = cast<Subscript>(e);
            ExprNode*         base = nullptr;
            split_chain<Subscript, ExprNode*>(head, chain, base);
            expr(base);
            for (Subscript* n: chain) {
                expr(n->slice);
            }
            break;
        }
        case NodeKind::Starred: expr(cast<Starred>(e)->value); break;
        case NodeKind::ListExpr: exprs(cast<ListExpr>(e)->elts); break;
        case NodeKind::TupleExpr: exprs(cast<TupleExpr>(e)->elts); break;
        case NodeKind::Slice:
            opt(cast<Slice>(e)->lower);
            opt(cast<Slice>(e)->upper);
            opt(cast<Slice>(e)->step);
            break;
        default: break;
        }
    }

    // the value and the format spec of a f-string replacement field
    void formatted(FormattedValue* fv) {
        expr(fv->value);
        if (fv->format_spec != nullptr) {
            ExprNode* spec = fv->format_spec;
            children(spec);
        }
    }

    void stmt_children(StmtNode* s) {
        if (s == nullptr) {
            return;
        }
        switch (s->kind) {
        case NodeKind::FunctionDef: {
            FunctionDef* n = cast<FunctionDef>(s);
            for (Decorator& deco: n->decorator_list) {
                expr(deco.expr);
            }
            arguments(n->args);
            bind(n->name, false);
            for (TypeParam& param: n->type_params) {
                bind(param.name, false);
            }
            scope_begin(n);
            parameters(n->args);
            body(n->body);
            scope_end(n);
            break;
        }
        case NodeKind::ClassDef: {
            ClassDef* n = cast<ClassDef>(s);
            for (Decorator& deco: n->decorator_list) {
                expr(deco.expr);
            }
            bind(n->name, false);
            for (TypeParam& param: n->type_params) {
                bind(param.name, false);
            }
            scope_begin(n);
            body(n->body);
            scope_end(n);
            break;
        }
        case NodeKind::Return: opt(cast<Return>(s)->value); break;
        case NodeKind::Delete:
            for (ExprNode*& t: cast<Delete>(s)->targets) {
                target(t);
            }
            break;
        case NodeKind::Assign:
            expr(cast<Assign>(s)->value);
            for (ExprNode*& t: cast<Assign>(s)->targets) {
                target(t);
            }
            break;
        case NodeKind::AugAssign:
            expr(cast<AugAssign>(s)->value);
            target(cast<AugAssign>(s)->target);
            break;
        case NodeKind::AnnAssign:
            opt(cast<AnnAssign>(s)->value);
            target(cast<AnnAssign>(s)->target);
            break;
        case NodeKind::For: {
            For* n = cast<For>(s);
            expr(n->iter);
            target(n->target);
            body(n->body);
            body(n->orelse);
            break;
        }
        case NodeKind::While: {
            While* n = cast<While>(s);
            expr(n->test);
            body(n->body);
            body(n->orelse);
            break;
        }
        case NodeKind::If: {
            If* n = cast<If>(s);
            expr(n->test);
            body(n->body);
            for (std::size_t i = 0; i < n->tests.size(); i++) {
                expr(n->tests[i]);
                if (i < n->bodies.size()) {
                    body(n->bodies[i]);
                }
            }
            body(n->orelse);
            break;
        }
        case NodeKind::With: {
            With* n = cast<With>(s);
            for (WithItem& item: n->items) {
                expr(item.context_expr);
                if (item.optional_vars.has_value() && item.optional_vars.value() != nullptr) {
                    target(item.optional_vars.value());
                }
            }
            body(n->body);
            break;
        }
        case NodeKind::Raise:
            opt(cast<Raise>(s)->exc);
            opt(cast<Raise>(s)->cause);
            break;
        case NodeKind::Try: {
            Try* n = cast<Try>(s);
            body(n->body);
            for (ExceptHandler& handler: n->handlers) {
                if (handler.name.has_value()) {
                    bind(handler.name.value(), false);
                }
                body(handler.body);
            }
            body(n->orelse);
            body(n->finalbody);
            break;
        }
        case NodeKind::Assert:
            expr(cast<Assert>(s)->test);
            opt(cast<Assert>(s)->msg);
            break;
        case NodeKind::Import:
            for (Alias& alias: cast<Import>(s)->names) {
                if (alias.asname.has_value()) {
                    bind(alias.asname.value(), false);
                } else {
                    // import a.b binds a
                    StringView  full = alias.name;
                    std::size_t dot  = full.find('.');
                    bind(StringRef(String(full.substr(0, dot).data(), full.substr(0, dot).size())), false);
                }
            }
            break;
        case NodeKind::ImportFrom:
            for (Alias& alias: cast<ImportFrom>(s)->names) {
                bind(alias.asname.has_value() ? alias.asname.value() : alias.name, false);
            }
            break;
        case NodeKind::Global:
            for (Identifier& name: cast<Global>(s)->names) {
                bind(name, true);
            }
            break;
        case NodeKind::Nonlocal:
            for (Identifier& name: cast<Nonlocal>(s)->names) {
                bind(name, true);
            }
            break;
        case NodeKind::Expr: expr(cast<Expr>(s)->value); break;
        case NodeKind::Match: {
            Match* n = cast<Match>(s);
            expr(n->subject);
            for (MatchCase& branch: n->cases) {
                pattern(branch.pattern);
                opt(branch.guard);
                body(branch.body);
            }
            break;
        }
        case NodeKind::Inline: body(cast<Inline>(s)->body); break;
        case NodeKind::TypeAlias:
            bind(cast<TypeAlias>(s)->name, false);
            for (TypeParam& param: cast<TypeAlias>(s)->type_params) {
                bind(param.name, false);
            }
            break;
        default: break;
        }
    }
};

// an expression of a value, not of a type: it has an expression the lowering makes statements
// of (:=, lambda, comprehension, and / or, if else, chained comparison, yield, await). An
// annotation like this is lowered like the other expressions (python evaluates it), sema does
// not take it for a type
inline bool is_value_expression(ExprNode* expr) {
    struct Find: Walk {
        bool found = false;
        void expr(ExprNode*& slot) override {
            if (found || slot == nullptr) {
                return;
            }
            switch (slot->kind) {
            case NodeKind::BoolOp:
            case NodeKind::IfExp:
            case NodeKind::NamedExpr:
            case NodeKind::Lambda:
            case NodeKind::ListComp:
            case NodeKind::SetComp:
            case NodeKind::DictComp:
            case NodeKind::GeneratorExp:
            case NodeKind::Yield:
            case NodeKind::YieldFrom:
            case NodeKind::Await: found = true; return;
            case NodeKind::Compare:
                if (cast<Compare>(slot)->ops.size() > 1) {
                    found = true;
                    return;
                }
                break;
            case NodeKind::Name:
                if (cast<Name>(slot)->value_annotation) {
                    found = true;
                    return;
                }
                break;
            default: break;
            }
            children(slot);
        }
    } find;
    ExprNode* slot = expr;
    find.expr(slot);
    return find.found;
}

}  // namespace comptime
}  // namespace lython
