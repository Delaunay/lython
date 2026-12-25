#include "comptime/purity.h"

#include "comptime/constant.h"
#include "comptime/walk.h"

#include <set>

namespace lython {
namespace comptime {

std::string to_std(StringRef const& ref) {
    StringView view = ref;
    return std::string(view.data(), view.size());
}

NameId name_id(std::string const& name) { return StringRef(String(name.data(), name.size())).__id__(); }

std::unordered_set<NameId> name_set(std::initializer_list<const char*> names) {
    std::unordered_set<NameId> ids;
    for (const char* name: names) {
        ids.insert(name_id(std::string(name)));
    }
    return ids;
}

namespace {

// the names that let a module change its namespace or the builtins
bool is_dynamic_name(NameId name) {
    static const std::unordered_set<NameId> names = name_set({
        "globals", "vars", "locals", "exec", "eval", "__builtins__", "__import__", "__dict__",
    });
    return names.count(name) > 0;
}

struct Bindings: public Walk {
    ModuleNames& names;

    Bindings(ModuleNames& n): names(n) {}

    void bind(StringRef const& name, bool declared) override { names.bindings[name_id(name)] += declared ? 2 : 1; }

    void target(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (Name* n = cast<Name>(e)) {
            names.bindings[name_id(n->id)] += 1;
            return;
        }
        if (Attribute* attr = cast<Attribute>(e)) {
            if (Name* owner = cast<Name>(attr->value)) {
                names.mutated.insert(name_id(owner->id));
            }
        }
        target_loads(e);
    }

    void expr(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr) {
            return;
        }
        if (Name* n = cast<Name>(e)) {
            if (is_dynamic_name(name_id(n->id))) {
                names.dynamic = true;
            }
            return;
        }
        children(e);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }

    void stmt(StmtNode* s) override {
        if (Import* imp = cast<Import>(s)) {
            for (Alias& alias: imp->names) {
                if (to_std(alias.name) == "builtins") {
                    names.dynamic = true;
                }
            }
        }
        if (ImportFrom* imp = cast<ImportFrom>(s)) {
            if (imp->module.has_value() && to_std(imp->module.value()) == "builtins") {
                names.dynamic = true;
            }
            for (Alias& alias: imp->names) {
                if (to_std(alias.name) == "*") {
                    names.dynamic = true;
                }
            }
        }
        stmt_children(s);
    }
};

// The names a function binds (its locals: no global / nonlocal is allowed in a pure function)
struct Locals: public Walk {
    std::unordered_set<NameId> names;

    void bind(StringRef const& name, bool) override { names.insert(name_id(name)); }

    void target(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            names.insert(name_id(n->id));
            return;
        }
        target_loads(slot);
    }

    void expr(ExprNode*& slot) override {
        if (cast<Name>(slot) == nullptr) {
            children(slot);
        }
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

struct PureBody: public Walk {
    ModuleNames const&                 names;
    std::function<bool(NameId)> const& global_ok;
    std::unordered_set<NameId> const&  locals;
    std::string                        reason;

    PureBody(ModuleNames const& n, std::function<bool(NameId)> const& ok, std::unordered_set<NameId> const& l):
        names(n),
        global_ok(ok), locals(l) {}

    void fail(std::string const& why) {
        if (reason.empty()) {
            reason = why;
        }
    }

    bool local_name(ExprNode* e) {
        Name* n = cast<Name>(e);
        return n != nullptr && locals.count(name_id(n->id)) > 0;
    }

    void bind(StringRef const& name, bool) override { fail("binds " + to_std(name)); }

    void scope_begin(Node*) override { fail("has a nested scope"); }

    // the targets: the locals, the items of the values the locals hold
    void target(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr || !reason.empty()) {
            return;
        }
        switch (e->kind) {
        case NodeKind::Name: return;
        case NodeKind::Attribute: fail("sets an attribute"); return;
        case NodeKind::Subscript:
            if (!local_name(cast<Subscript>(e)->value)) {
                fail("sets an item of a value it does not own");
                return;
            }
            target_loads(e);
            return;
        case NodeKind::TupleExpr:
        case NodeKind::ListExpr:
        case NodeKind::Starred: target_loads(e); return;
        default: fail("assigns an expression the folding does not evaluate"); return;
        }
    }

    void expr(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr || !reason.empty()) {
            return;
        }
        switch (e->kind) {
        case NodeKind::Constant: return;
        case NodeKind::Name: {
            NameId id = name_id(cast<Name>(e)->id);
            if (locals.count(id)) {
                return;
            } else if (names.is_builtin(id) && is_pure_builtin(id)) {
                return;
            } else if (global_ok(id)) {
                return;
            }
            fail("reads " + to_std(cast<Name>(e)->id));
            return;
        }
        case NodeKind::Attribute: {
            Attribute* attr = cast<Attribute>(e);
            if (!is_pure_attribute(attr->attr)) {
                fail("reads the attribute " + to_std(attr->attr));
            }
            children(e);
            return;
        }
        case NodeKind::Subscript: children(e); return;
        case NodeKind::BoolOp:
        case NodeKind::NamedExpr:
        case NodeKind::BinOp:
        case NodeKind::UnaryOp:
        case NodeKind::IfExp:
        case NodeKind::DictExpr:
        case NodeKind::SetExpr:
        case NodeKind::ListComp:
        case NodeKind::GeneratorExp:
        case NodeKind::SetComp:
        case NodeKind::DictComp:
        case NodeKind::Compare:
        case NodeKind::Call:
        case NodeKind::JoinedStr:
        case NodeKind::FormattedValue:
        case NodeKind::Starred:
        case NodeKind::ListExpr:
        case NodeKind::TupleExpr:
        case NodeKind::Slice: children(e); return;
        default: fail("uses an expression the folding does not evaluate"); return;
        }
    }
    bool enter_operation(ExprNode*& slot) override { return reason.empty(); }

    void stmt(StmtNode* s) override {
        if (!reason.empty()) {
            return;
        }
        switch (s->kind) {
        case NodeKind::Expr:
        case NodeKind::Assign:
        case NodeKind::AugAssign:
        case NodeKind::Return:
        case NodeKind::If:
        case NodeKind::While:
        case NodeKind::Break:
        case NodeKind::Continue:
        case NodeKind::Pass:
        case NodeKind::Assert:
        case NodeKind::Raise: stmt_children(s); return;
        case NodeKind::AnnAssign:
            // the annotation of a local variable is not evaluated
            if (cast<Name>(cast<AnnAssign>(s)->target) == nullptr) {
                fail("annotates an attribute or an item");
                return;
            }
            stmt_children(s);
            return;
        case NodeKind::For:
            if (cast<For>(s)->async) {
                fail("has an async for");
                return;
            }
            stmt_children(s);
            return;
        default: fail("has a statement the folding does not evaluate"); return;
        }
    }
};

// The names bound by the code of a factory itself (its parameters, assignments, the functions and
// classes it defines), not by the scopes nested in it
struct FactoryLocals: public Walk {
    std::unordered_set<NameId> names;
    int                        depth = 0;

    void bind(StringRef const& name, bool) override {
        if (depth == 0) {
            names.insert(name_id(name));
        }
    }
    void scope_begin(Node*) override { depth += 1; }
    void scope_end(Node*) override { depth -= 1; }

    void target(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            if (depth == 0) {
                names.insert(name_id(n->id));
            }
            return;
        }
        target_loads(slot);
    }

    void expr(ExprNode*& slot) override {
        if (cast<Name>(slot) == nullptr) {
            children(slot);
        }
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

struct FactoryBody: public Walk {
    ModuleNames const&                 names;
    std::function<bool(NameId)> const& global_ok;
    std::unordered_set<NameId> const&  locals;
    std::string                        reason;
    int                                depth = 0;  // the nested scopes the walk is in

    FactoryBody(ModuleNames const& n, std::function<bool(NameId)> const& ok, std::unordered_set<NameId> const& l):
        names(n), global_ok(ok), locals(l) {}

    void fail(std::string const& why) {
        if (reason.empty()) {
            reason = why;
        }
    }

    void scope_begin(Node*) override { depth += 1; }
    void scope_end(Node*) override { depth -= 1; }

    void target(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr || !reason.empty()) {
            return;
        }
        if (depth > 0) {
            target_loads(e);
            return;
        }
        switch (e->kind) {
        case NodeKind::Name: return;
        case NodeKind::Attribute:
        case NodeKind::Subscript:
        case NodeKind::TupleExpr:
        case NodeKind::ListExpr:
        case NodeKind::Starred: target_loads(e); return;
        default: fail("assigns an expression the folding does not evaluate"); return;
        }
    }

    void expr(ExprNode*& slot) override {
        ExprNode* e = slot;
        if (e == nullptr || !reason.empty()) {
            return;
        }
        if (Name* n = cast<Name>(e)) {
            NameId id = name_id(n->id);
            if (is_denied_name(id)) {
                fail("reads " + to_std(n->id));
                return;
            }
            // the nested functions read their names when they run
            if (depth > 0 || locals.count(id)) {
                return;
            }
            if (names.is_builtin(id) && (is_pure_builtin(id) || is_factory_builtin(id))) {
                return;
            }
            if (global_ok(id)) {
                return;
            }
            fail("reads " + to_std(n->id));
            return;
        }
        if (Attribute* attr = cast<Attribute>(e)) {
            if (is_denied_attribute(name_id(attr->attr))) {
                fail("reads the attribute " + to_std(attr->attr));
                return;
            }
        }
        if (depth == 0) {
            switch (e->kind) {
            case NodeKind::Yield:
            case NodeKind::YieldFrom:
            case NodeKind::Await: fail("is a generator or a coroutine"); return;
            default: break;
            }
        }
        children(e);
    }
    bool enter_operation(ExprNode*& slot) override { return reason.empty(); }

    void stmt(StmtNode* s) override {
        if (!reason.empty()) {
            return;
        }
        switch (s->kind) {
        case NodeKind::Global:
        case NodeKind::Nonlocal: fail("has a global or nonlocal statement"); return;
        default: break;
        }
        if (depth > 0) {
            stmt_children(s);
            return;
        }
        switch (s->kind) {
        case NodeKind::Expr:
        case NodeKind::Assign:
        case NodeKind::AugAssign:
        case NodeKind::AnnAssign:
        case NodeKind::Return:
        case NodeKind::If:
        case NodeKind::While:
        case NodeKind::Break:
        case NodeKind::Continue:
        case NodeKind::Pass:
        case NodeKind::Assert:
        case NodeKind::Raise:
        case NodeKind::Try:
        case NodeKind::Delete:
        case NodeKind::FunctionDef:
        case NodeKind::ClassDef: stmt_children(s); return;
        case NodeKind::For:
            if (cast<For>(s)->async) {
                fail("has an async for");
                return;
            }
            stmt_children(s);
            return;
        default: fail("has a statement the folding does not evaluate"); return;
        }
    }
};

}  // namespace

bool is_factory_builtin(NameId name) {
    static const std::unordered_set<NameId> names = name_set({
        "setattr", "getattr", "hasattr", "delattr", "staticmethod", "classmethod", "property", "super",
    });
    return names.count(name) > 0;
}

bool is_denied_attribute(NameId name) {
    static const std::unordered_set<NameId> names = name_set({
        "__globals__", "__code__", "__closure__", "__builtins__", "__module__", "__subclasses__",
        "f_globals", "f_locals", "f_back", "f_builtins", "gi_frame", "cr_frame", "ag_frame", "tb_frame",
    });
    return names.count(name) > 0;
}

bool is_denied_name(NameId name) {
    static const std::unordered_set<NameId> names = name_set({
        "id", "hash", "globals", "vars", "locals", "exec", "eval", "compile", "__import__", "input", "open",
        "breakpoint", "__builtins__",
    });
    return names.count(name) > 0;
}

std::string
FactoryPurity::check(FunctionDef* def, ModuleNames const& names, std::function<bool(NameId)> const& global_ok) {
    if (def->async) {
        return "async";
    }
    if (!def->decorator_list.empty()) {
        return "decorated";
    }
    if (!def->type_params.empty()) {
        return "generic";
    }
    if (!names.bound_once(name_id(def->name))) {
        return "rebound";
    }
    for (ExprNode* value: def->args.defaults) {
        if (!is_constant(value)) {
            return "a default value is not a constant";
        }
    }
    for (ExprNode* value: def->args.kw_defaults) {
        if (value != nullptr && !is_constant(value)) {
            return "a default value is not a constant";
        }
    }

    FactoryLocals locals;
    locals.parameters(def->args);
    locals.body(def->body);

    FactoryBody body(names, global_ok, locals.names);
    body.body(def->body);
    return body.reason;
}

std::string DefinitionPurity::check(StmtNode* def, ModuleNames const& names) {
    std::unordered_set<NameId>  locals;
    std::function<bool(NameId)> none = [](NameId) { return false; };
    FactoryBody                 body(names, none, locals);
    body.depth = 1;  // the code runs when the definition is made or called: any name
    body.stmt_children(def);
    return body.reason;
}

void ModuleNames::analyse(Module* mod) {
    Bindings walk(*this);
    walk.body(mod->body);
}

bool is_pure_builtin(std::string const& name) { return is_pure_builtin(name_id(name)); }

bool is_pure_builtin(NameId name) {
    static const std::unordered_set<NameId> pure = name_set({
        // functions
        "abs", "all", "any", "ascii", "bin", "callable", "chr", "divmod", "enumerate", "filter", "format",
        "hex", "isinstance", "issubclass", "iter", "len", "map", "max", "min", "next", "oct", "ord", "pow",
        "repr", "reversed", "round", "sorted", "sum", "zip",
        // types
        "bool", "bytes", "complex", "dict", "float", "frozenset", "int", "list", "object", "range", "set",
        "slice", "str", "tuple", "type",
        // exceptions (a pure function can raise)
        "ArithmeticError", "AssertionError", "Exception", "IndexError", "KeyError", "LookupError",
        "NotImplementedError", "OverflowError", "RuntimeError", "StopIteration", "TypeError", "ValueError",
        "ZeroDivisionError",
        // values
        "Ellipsis", "NotImplemented",
    });
    return pure.count(name) > 0;
}

bool is_pure_attribute(StringRef const& name) {
    StringView view = name;
    return !view.empty() && view[0] != '_';
}

bool is_final_annotation(ExprNode const* annotation) {
    if (Subscript const* sub = cast<Subscript>(annotation)) {
        annotation = sub->value;
    }
    if (Name const* n = cast<Name>(annotation)) {
        return to_std(n->id) == "Final";
    }
    if (Attribute const* attr = cast<Attribute>(annotation)) {
        Name const* owner = cast<Name>(attr->value);
        return owner != nullptr && to_std(owner->id) == "typing" && to_std(attr->attr) == "Final";
    }
    return false;
}

std::string
FunctionPurity::check(FunctionDef* def, ModuleNames const& names, std::function<bool(NameId)> const& global_ok) {
    if (def->async) {
        return "async";
    }
    if (!def->decorator_list.empty()) {
        return "decorated";
    }
    if (!def->type_params.empty()) {
        return "generic";
    }
    if (!names.bound_once(name_id(def->name))) {
        return "rebound";
    }
    for (ExprNode* value: def->args.defaults) {
        if (!is_constant(value)) {
            return "a default value is not a constant";
        }
    }
    for (ExprNode* value: def->args.kw_defaults) {
        if (value != nullptr && !is_constant(value)) {
            return "a default value is not a constant";
        }
    }

    Locals locals;
    locals.parameters(def->args);
    locals.body(def->body);

    PureBody pure(names, global_ok, locals.names);
    pure.body(def->body);
    return pure.reason;
}

}  // namespace comptime
}  // namespace lython
