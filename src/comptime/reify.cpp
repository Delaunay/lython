#include "comptime/reify.h"

#include "ast/ops/treewalk.h"
#include "comptime/walk.h"
#include "rvm/vm.h"

namespace lython {
namespace comptime {

namespace {

struct CopyTrait {
    using StmtRet = StmtNode*;
    using ExprRet = ExprNode*;
    using ModRet  = ModNode*;
    using PatRet  = Pattern*;
    using IsConst = std::false_type;
    using Trace   = std::false_type;

    enum
    {
        MaxRecursionDepth = LY_MAX_VISITOR_RECURSION_DEPTH
    };
};

// a deep copy of a tree, owned by `owner`
struct Copier: public TreeWalk<Copier, false, CopyTrait> {};

StmtNode* copy_stmt(StmtNode* s, Node* owner) {
    Copier copier;
    copier.parents.push_back(owner);
    return copier.exec(s, 0);
}

ExprNode* copy_expr(ExprNode* e, Node* owner) {
    Copier copier;
    copier.parents.push_back(owner);
    return copier.exec(e, 0);
}

std::string str_of(rvm::TValue v) { return v.is<rvm::String>() ? v.as<rvm::String>()->data : std::string(); }

StringRef identifier(std::string const& name) { return StringRef(String(name.data(), name.size())); }

bool is_identifier(std::string const& name) {
    if (name.empty() || std::isdigit((unsigned char)name[0])) {
        return false;
    }
    for (char c: name) {
        if (!(std::isalnum((unsigned char)c) || c == '_')) {
            return false;
        }
    }
    return true;
}

// the names bound anywhere in a definition (its parameters, the nested scopes included)
struct Bound: public Walk {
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
        if (NamedExpr* n = cast<NamedExpr>(slot)) {
            target(n->target);
            expr(n->value);
            return;
        }
        if (cast<Name>(slot) == nullptr) {
            children(slot);
        }
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

// the names read anywhere in a definition
struct Read: public Walk {
    std::unordered_set<NameId> names;

    void expr(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            names.insert(name_id(n->id));
            return;
        }
        children(slot);
    }
    void stmt(StmtNode* s) override {
        annotations(s);
        stmt_children(s);
    }
    // the annotations of the nested definitions are evaluated when they run
    void annotations(StmtNode* s) {
        if (FunctionDef* def = cast<FunctionDef>(s)) {
            for (Array<Arg>* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
                for (Arg& a: *args) {
                    opt(a.annotation);
                }
            }
            if (def->args.vararg.has_value()) {
                opt(def->args.vararg.value().annotation);
            }
            if (def->args.kwarg.has_value()) {
                opt(def->args.kwarg.value().annotation);
            }
            opt(def->returns);
        }
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

// the free variables of a function replaced by the expressions of their values
struct Substitute: public Walk {
    std::unordered_map<NameId, ExprNode*> values;
    Node*                                 owner;

    Substitute(Node* o): owner(o) {}

    void expr(ExprNode*& slot) override {
        if (Name* n = cast<Name>(slot)) {
            auto it = values.find(name_id(n->id));
            if (it != values.end()) {
                ExprNode* value = copy_expr(it->second, owner);
                CommonAttributes& loc = *value;
                loc.lineno         = n->lineno;
                loc.col_offset     = n->col_offset;
                loc.end_lineno     = n->end_lineno;
                loc.end_col_offset = n->end_col_offset;
                slot               = value;
            }
            return;
        }
        children(slot);
    }
    void stmt(StmtNode* s) override {
        if (FunctionDef* def = cast<FunctionDef>(s)) {
            for (Array<Arg>* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
                for (Arg& a: *args) {
                    opt(a.annotation);
                }
            }
            if (def->args.vararg.has_value()) {
                opt(def->args.vararg.value().annotation);
            }
            if (def->args.kwarg.has_value()) {
                opt(def->args.kwarg.value().annotation);
            }
            opt(def->returns);
        }
        if (AnnAssign* ann = cast<AnnAssign>(s)) {
            expr(ann->annotation);
        }
        stmt_children(s);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

struct Qualnames {
    SourceIndex& index;
    // the qualnames of the enclosing scopes, whether each is a function
    std::vector<std::pair<std::string, bool>> scopes;

    std::string qualify(std::string const& name) const {
        if (scopes.empty()) {
            return name;
        }
        return scopes.back().first + (scopes.back().second ? ".<locals>." : ".") + name;
    }
    bool in_function() const {
        for (auto const& scope: scopes) {
            if (scope.second) {
                return true;
            }
        }
        return false;
    }

    void add_def(std::string const& qualname, int line, Node* node) {
        auto key = std::make_pair(qualname, line);
        auto it  = index.defs.find(key);
        if (it != index.defs.end()) {
            if (it->second.node != node) {
                it->second.node = nullptr;  // ambiguous
            }
            return;
        }
        index.defs[key] = SourceIndex::Entry{node, in_function()};
    }

    void body(Array<StmtNode*>& stmts) {
        for (StmtNode* s: stmts) {
            stmt(s);
        }
    }

    void stmt(StmtNode* s);
    void expr(ExprNode* e);
};

// the lambdas of an expression
struct Lambdas: public Walk {
    Qualnames& names;
    Lambdas(Qualnames& n): names(n) {}

    void expr(ExprNode*& slot) override {
        if (Lambda* n = cast<Lambda>(slot)) {
            std::string qualname = names.qualify("<lambda>");
            names.add_def(qualname, n->lineno, n);
            arguments(n->args);
            names.scopes.push_back({qualname, true});
            expr(n->body);
            names.scopes.pop_back();
            return;
        }
        children(slot);
    }
    // the nested statements are indexed by Qualnames
    void stmt(StmtNode* s) override {
        if (s->kind == NodeKind::FunctionDef || s->kind == NodeKind::ClassDef) {
            names.stmt(s);
            return;
        }
        stmt_children(s);
    }
    bool enter_operation(ExprNode*& slot) override { return true; }
};

void Qualnames::expr(ExprNode* e) {
    Lambdas lambdas(*this);
    lambdas.expr(e);
}

void Qualnames::stmt(StmtNode* s) {
    if (FunctionDef* def = cast<FunctionDef>(s)) {
        Lambdas lambdas(*this);
        for (Decorator& deco: def->decorator_list) {
            lambdas.expr(deco.expr);
        }
        lambdas.arguments(def->args);
        std::string qualname = qualify(to_std(def->name));
        add_def(qualname, def->lineno, def);
        if (!def->decorator_list.empty() && def->decorator_list[0].expr != nullptr) {
            // the code of a decorated def starts at its first decorator
            add_def(qualname, def->decorator_list[0].expr->lineno, def);
        }
        scopes.push_back({qualname, true});
        body(def->body);
        scopes.pop_back();
        return;
    }
    if (ClassDef* cls = cast<ClassDef>(s)) {
        Lambdas lambdas(*this);
        for (Decorator& deco: cls->decorator_list) {
            lambdas.expr(deco.expr);
        }
        std::string qualname = qualify(to_std(cls->name));
        auto        it       = index.classes.find(qualname);
        if (it == index.classes.end()) {
            index.classes[qualname] = SourceIndex::ClassEntry{cls, in_function()};
        } else if (it->second.node != cls) {
            it->second.node = nullptr;
        }
        scopes.push_back({qualname, false});
        body(cls->body);
        scopes.pop_back();
        return;
    }
    // the lambdas of the statement and the definitions nested in its bodies
    Lambdas lambdas(*this);
    lambdas.stmt(s);
}

// the annotation of `name` in the source of a def / lambda (`return`: its return annotation)
ExprNode* source_annotation(Node* node, std::string const& name) {
    FunctionDef* def = cast<FunctionDef>(node);
    if (def == nullptr) {
        return nullptr;
    }
    if (name == "return") {
        return def->returns.has_value() ? def->returns.value() : nullptr;
    }
    for (Array<Arg>* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
        for (Arg& a: *args) {
            if (to_std(a.arg) == name) {
                return a.annotation.has_value() ? a.annotation.value() : nullptr;
            }
        }
    }
    for (Optional<Arg>* a: {&def->args.vararg, &def->args.kwarg}) {
        if (a->has_value() && to_std(a->value().arg) == name) {
            return a->value().annotation.has_value() ? a->value().annotation.value() : nullptr;
        }
    }
    return nullptr;
}

Arg* find_param(FunctionDef* def, std::string const& name) {
    for (Array<Arg>* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
        for (Arg& a: *args) {
            if (to_std(a.arg) == name) {
                return &a;
            }
        }
    }
    for (Optional<Arg>* a: {&def->args.vararg, &def->args.kwarg}) {
        if (a->has_value() && to_std(a->value().arg) == name) {
            return &a->value();
        }
    }
    return nullptr;
}

void clear_annotations(FunctionDef* def) {
    for (Array<Arg>* args: {&def->args.posonlyargs, &def->args.args, &def->args.kwonlyargs}) {
        for (Arg& a: *args) {
            a.annotation = Optional<ExprNode*>();
        }
    }
    for (Optional<Arg>* a: {&def->args.vararg, &def->args.kwarg}) {
        if (a->has_value()) {
            a->value().annotation = Optional<ExprNode*>();
        }
    }
    def->returns = Optional<ExprNode*>();
}

}  // namespace

// SourceIndex
// -----------

void SourceIndex::add(Array<StmtNode*>& body) {
    Qualnames names{*this, {}};
    names.body(body);
}

SourceIndex::Entry const* SourceIndex::find(std::string const& qualname, int line) const {
    auto it = defs.find(std::make_pair(qualname, line));
    if (it == defs.end() || it->second.node == nullptr) {
        return nullptr;
    }
    return &it->second;
}

SourceIndex::ClassEntry const* SourceIndex::find_class(std::string const& qualname) const {
    auto it = classes.find(qualname);
    if (it == classes.end() || it->second.node == nullptr) {
        return nullptr;
    }
    return &it->second;
}

// Reifier
// -------

Reifier::Reifier(rvm::VM&                    vm,
                 Node*                       owner,
                 ModuleNames const&          names,
                 SourceIndex const&          sources,
                 rvm::Dict*                  globals,
                 std::function<bool(NameId)> module_name,
                 std::unordered_set<NameId>& taken,
                 CommonAttributes const*     where):
    vm(vm),
    owner(owner), names(names), sources(sources), globals(globals), module_name(std::move(module_name)),
    taken(taken), where(where) {
    // the values made at compile time go back in the tree whatever their size: they are made
    // once, when the module runs
    limits = ConstantLimits{1 << 20, 1 << 16, 1 << 16};
}

bool Reifier::fail(std::string const& why) {
    if (reason.empty()) {
        reason = why;
    }
    return false;
}

void Reifier::locate(CommonAttributes* node) {
    if (where != nullptr) {
        node->lineno         = where->lineno;
        node->col_offset     = where->col_offset;
        node->end_lineno     = where->end_lineno;
        node->end_col_offset = where->end_col_offset;
    }
}

Name* Reifier::name_load(StringRef const& id) {
    Name* n = make<Name>();
    n->id   = id;
    n->ctx  = ExprContext::Load;
    return n;
}

Name* Reifier::name_store(StringRef const& id) {
    Name* n = make<Name>();
    n->id   = id;
    n->ctx  = ExprContext::Store;
    return n;
}

Constant* Reifier::str_constant(std::string const& value) {
    Constant* cst = make<Constant>();
    cst->value    = make_value<String>(String(value.data(), value.size()));
    return cst;
}

Assign* Reifier::assign(ExprNode* target, ExprNode* value) {
    Assign* a = make<Assign>();
    a->targets.push_back(target);
    a->value = value;
    return a;
}

StringRef Reifier::fresh_name(std::string const& base) {
    std::string clean;
    for (char c: base) {
        clean += (std::isalnum((unsigned char)c) || c == '_') ? c : '_';
    }
    std::size_t start = clean.find_first_not_of('_');
    clean             = start == std::string::npos ? std::string("value") : clean.substr(start);
    std::string name  = "_ct_" + clean;
    // the suffixes below were taken: thousands of definitions have the same base name
    int& next = suffixes[clean];
    while (taken.count(name_id(name)) > 0) {
        name = "_ct_" + clean + "_" + std::to_string(++next);
    }
    taken.insert(name_id(name));
    return identifier(name);
}

bool Reifier::fixup(StringRef const& owner_name, const char* attr, ExprNode* value, Array<StmtNode*>& body) {
    if (value == nullptr) {
        return false;
    }
    ExprNode* owner = name_load(owner_name);
    if (through_func) {
        Attribute* func = make<Attribute>();
        func->value     = owner;
        func->attr      = identifier("__func__");
        func->ctx       = ExprContext::Load;
        owner           = func;
    }
    Attribute* target = make<Attribute>();
    target->value     = owner;
    target->attr      = identifier(attr);
    target->ctx       = ExprContext::Store;
    body.push_back(assign(target, value));
    return true;
}

ExprNode* Reifier::builtin_name(rvm::TValue value) {
    if (!value.is_obj() || vm.builtins == nullptr) {
        return nullptr;
    }
    for (rvm::HashTable::Entry const& entry: vm.builtins->table.entries) {
        if (entry.alive && entry.value.same(value) && entry.key.is<rvm::String>()) {
            std::string const& name = entry.key.as<rvm::String>()->data;
            if (names.is_builtin(name) && !name.empty() && name[0] != '_') {
                return name_load(identifier(name));
            }
        }
    }
    return nullptr;
}

ExprNode* Reifier::module_value_name(rvm::TValue value) {
    if (!value.is_obj() || globals == nullptr) {
        return nullptr;
    }
    for (rvm::HashTable::Entry const& entry: globals->table.entries) {
        if (entry.alive && entry.value.same(value) && entry.key.is<rvm::String>()) {
            std::string const& name = entry.key.as<rvm::String>()->data;
            if (module_name(name_id(name))) {
                return name_load(identifier(name));
            }
        }
    }
    return nullptr;
}

ExprNode* Reifier::expression(rvm::TValue value, bool deferred, std::string const& hint) {
    if (made_nodes > max_nodes) {
        fail("the code made is too large");
        return nullptr;
    }
    if (value.is<rvm::String>() && value.as<rvm::String>()->data.find("__comptime__") != std::string::npos) {
        // the name of the module of the compile time evaluations (fold.cpp): not the program's
        fail("a value depends on the name of the module");
        return nullptr;
    }
    if (!value.is_obj() || value.o->kind == rvm::ObjType::Ellipsis) {
        ExprNode* cst = to_ast(vm, value, owner, limits, names.is_builtin("frozenset"));
        if (cst == nullptr) {
            fail("a value has no source form");
        }
        return cst;
    }
    rvm::GCObject* o  = value.o;
    auto           it = made.find(o);
    if (it != made.end()) {
        if (it->second.done || deferred) {
            return name_load(it->second.name);
        }
        fail("a value refers to itself");
        return nullptr;
    }
    if (ExprNode* name = builtin_name(value)) {
        return name;
    }
    if (ExprNode* name = module_value_name(value)) {
        return name;
    }
    if (o->subclass != nullptr) {
        fail("an instance of a user subclass of a builtin type has no source form");
        return nullptr;
    }

    switch (o->kind) {
    case rvm::ObjType::Instance: {
        rvm::Instance* inst = value.as<rvm::Instance>();
        if (inst->cls == vm.b.genericalias) {
            // list[int]: origin[args]
            rvm::TValue* origin = inst->attrs().find(vm.str("__origin__"));
            rvm::TValue* args   = inst->attrs().find(vm.str("__args__"));
            if (origin == nullptr || args == nullptr || !args->is<rvm::Tuple>()) {
                break;
            }
            ExprNode* base = expression(*origin, deferred);
            if (base == nullptr) {
                return nullptr;
            }
            std::vector<rvm::TValue> const& items = args->as<rvm::Tuple>()->items;
            ExprNode*                       index = nullptr;
            if (items.size() == 1) {
                index = expression(items[0], deferred);
            } else {
                TupleExpr* tuple = make<TupleExpr>();
                tuple->ctx       = ExprContext::Load;
                for (rvm::TValue item: items) {
                    ExprNode* elt = expression(item, deferred);
                    if (elt == nullptr) {
                        return nullptr;
                    }
                    tuple->elts.push_back(elt);
                }
                index = tuple;
            }
            if (index == nullptr) {
                return nullptr;
            }
            Subscript* sub = make<Subscript>();
            sub->value     = base;
            sub->slice     = index;
            sub->ctx       = ExprContext::Load;
            return sub;
        }
        break;
    }
    case rvm::ObjType::Tuple: {
        if (ExprNode* cst = to_ast(vm, value, owner, limits, names.is_builtin("frozenset"))) {
            return cst;
        }
        TupleExpr* tuple = make<TupleExpr>();
        tuple->ctx       = ExprContext::Load;
        for (rvm::TValue item: value.as<rvm::Tuple>()->items) {
            ExprNode* elt = expression(item, deferred);
            if (elt == nullptr) {
                return nullptr;
            }
            tuple->elts.push_back(elt);
        }
        return tuple;
    }
    case rvm::ObjType::Closure:
    case rvm::ObjType::Class:
    case rvm::ObjType::List:
    case rvm::ObjType::Dict:
    case rvm::ObjType::StaticMethod:
    case rvm::ObjType::ClassMethod:
    case rvm::ObjType::Property: {
        std::string base = hint.empty() ? "value" : hint;
        if (o->kind == rvm::ObjType::Closure) {
            rvm::Closure* fn = value.as<rvm::Closure>();
            base             = fn->name.is<rvm::String>() ? str_of(fn->name) : fn->proto->name;
        } else if (o->kind == rvm::ObjType::Class) {
            base = value.as<rvm::Class>()->name;
        }
        StringRef name = fresh_name(base);
        if (prelude == nullptr || !define(name, value, *prelude, true)) {
            return nullptr;
        }
        return name_load(name);
    }
    case rvm::ObjType::Set: {
        if (!value.as<rvm::Set>()->frozen) {
            StringRef name = fresh_name(hint.empty() ? "set" : hint);
            if (prelude == nullptr || !define(name, value, *prelude, true)) {
                return nullptr;
            }
            return name_load(name);
        }
        break;
    }
    default: break;
    }
    if (ExprNode* cst = to_ast(vm, value, owner, limits, names.is_builtin("frozenset"))) {
        return cst;
    }
    fail("a value of type '" + vm.class_of(value)->name + "' has no source form");
    return nullptr;
}

bool Reifier::define(StringRef const& name, rvm::TValue value, Array<StmtNode*>& body, bool stable) {
    if (!stable) {
        // the code made refers to the value by a name that keeps it
        StringRef hidden = fresh_name(to_std(name));
        if (!define(hidden, value, body, true)) {
            return false;
        }
        body.push_back(assign(name_store(name), name_load(hidden)));
        return true;
    }
    if (!value.is_obj() || made.count(value.o) > 0 || builtin_name(value) != nullptr ||
        module_value_name(value) != nullptr) {
        ExprNode* expr = expression(value, false);
        if (expr == nullptr) {
            return false;
        }
        body.push_back(assign(name_store(name), expr));
        return true;
    }

    rvm::GCObject* o = value.o;
    if (o->subclass != nullptr) {
        return fail("an instance of a user subclass of a builtin type has no source form");
    }
    switch (o->kind) {
    case rvm::ObjType::Closure: {
        made[o] = Made{name, false};
        if (!function_def(value.as<rvm::Closure>(), name, nullptr, StringRef(), body)) {
            return false;
        }
        made[o].done = true;
        return true;
    }
    case rvm::ObjType::Class: {
        rvm::Class* cls = value.as<rvm::Class>();
        if (cls->is_builtin) {
            return fail("the builtin class '" + cls->name + "' is not reachable by a name");
        }
        made[o] = Made{name, false};
        if (!class_def(cls, name, body)) {
            return false;
        }
        made[o].done = true;
        return true;
    }
    case rvm::ObjType::List: {
        made[o]        = Made{name, false};
        ListExpr* list = make<ListExpr>();
        list->ctx      = ExprContext::Load;
        for (rvm::TValue item: value.as<rvm::List>()->items) {
            ExprNode* elt = expression(item, false);
            if (elt == nullptr) {
                return false;
            }
            list->elts.push_back(elt);
        }
        body.push_back(assign(name_store(name), list));
        made[o].done = true;
        return true;
    }
    case rvm::ObjType::Dict: {
        made[o]        = Made{name, false};
        DictExpr* dict = make<DictExpr>();
        for (rvm::HashTable::Entry const& entry: value.as<rvm::Dict>()->table.entries) {
            if (!entry.alive) {
                continue;
            }
            ExprNode* key = expression(entry.key, false);
            ExprNode* val = key != nullptr ? expression(entry.value, false) : nullptr;
            if (val == nullptr) {
                return false;
            }
            dict->keys.push_back(key);
            dict->values.push_back(val);
        }
        body.push_back(assign(name_store(name), dict));
        made[o].done = true;
        return true;
    }
    case rvm::ObjType::Set: {
        rvm::Set* set = value.as<rvm::Set>();
        if (set->frozen) {
            break;
        }
        made[o]               = Made{name, false};
        Array<ExprNode*> elts;
        for (rvm::HashTable::Entry const& entry: set->table.entries) {
            if (!entry.alive) {
                continue;
            }
            ExprNode* elt = expression(entry.key, false);
            if (elt == nullptr) {
                return false;
            }
            elts.push_back(elt);
        }
        if (elts.empty()) {
            if (!names.is_builtin("set")) {
                return fail("set is rebound");
            }
            Call* call = make<Call>();
            call->func = name_load(identifier("set"));
            body.push_back(assign(name_store(name), call));
        } else {
            SetExpr* display = make<SetExpr>();
            display->elts    = elts;
            body.push_back(assign(name_store(name), display));
        }
        made[o].done = true;
        return true;
    }
    case rvm::ObjType::StaticMethod:
    case rvm::ObjType::ClassMethod:
    case rvm::ObjType::Property: {
        const char* wrapper = o->kind == rvm::ObjType::StaticMethod ? "staticmethod"
                              : o->kind == rvm::ObjType::ClassMethod ? "classmethod"
                                                                       : "property";
        if (!names.is_builtin(wrapper)) {
            return fail(std::string(wrapper) + " is rebound");
        }
        made[o]    = Made{name, false};
        Call* call = make<Call>();
        call->func = name_load(identifier(wrapper));
        std::vector<rvm::TValue> args;
        if (o->kind == rvm::ObjType::StaticMethod) {
            args.push_back(value.as<rvm::StaticMethod>()->fn);
        } else if (o->kind == rvm::ObjType::ClassMethod) {
            args.push_back(value.as<rvm::ClassMethod>()->fn);
        } else {
            rvm::Property* prop = value.as<rvm::Property>();
            args                = {prop->fget, prop->fset, prop->fdel};
            if (!prop->doc.is_none()) {
                args.push_back(prop->doc);
            }
        }
        for (rvm::TValue arg: args) {
            ExprNode* e = expression(arg, false);
            if (e == nullptr) {
                return false;
            }
            call->args.push_back(e);
        }
        body.push_back(assign(name_store(name), call));
        made[o].done = true;
        return true;
    }
    default: break;
    }
    ExprNode* expr = expression(value, false);
    if (expr == nullptr) {
        return false;
    }
    body.push_back(assign(name_store(name), expr));
    return true;
}

bool Reifier::function_def(rvm::Closure*     fn,
                           StringRef const&  name,
                           rvm::Class*       in_class,
                           StringRef const&  class_name,
                           Array<StmtNode*>& body,
                           Array<Decorator>  decorators) {
    rvm::Proto* proto = fn->proto;
    if (fn->globals != globals) {
        return fail("the function " + proto->qualname + " was not made by the module");
    }
    SourceIndex::Entry const* source = sources.find(proto->qualname, proto->firstlineno);
    if (source == nullptr) {
        return fail("the source of the function " + proto->qualname + " is not known");
    }
    if (!fn->type_params.is_undef()) {
        return fail("the function " + proto->qualname + " is generic");
    }

    FunctionDef* def = nullptr;
    if (FunctionDef* src = cast<FunctionDef>(source->node)) {
        if (!src->type_params.empty()) {
            return fail("the function " + proto->qualname + " is generic");
        }
        def = cast<FunctionDef>(copy_stmt(src, owner));
        def->decorator_list.clear();
    } else if (Lambda* src = cast<Lambda>(source->node)) {
        Lambda* copy = cast<Lambda>(copy_expr(src, owner));
        def          = owner->new_object<FunctionDef>();
        CommonAttributes& loc = *def;
        loc                   = static_cast<CommonAttributes const&>(*src);
        def->args             = copy->args;
        Return* ret           = owner->new_object<Return>();
        static_cast<CommonAttributes&>(*ret) = static_cast<CommonAttributes const&>(*src);
        ret->value                           = copy->body;
        def->body.push_back(ret);
    }
    if (def == nullptr) {
        return fail("the source of the function " + proto->qualname + " is not known");
    }
    def->name           = name;
    def->decorator_list = decorators;

    // the signature of the code is the one of the source
    int nposonly = int(def->args.posonlyargs.size());
    int nargs    = nposonly + int(def->args.args.size());
    if (nargs != proto->nargs || nposonly != proto->nposonly || int(def->args.kwonlyargs.size()) != proto->nkwonly ||
        def->args.vararg.has_value() != proto->has_vararg || def->args.kwarg.has_value() != proto->has_kwarg) {
        return fail("the source of the function " + proto->qualname + " does not match its code");
    }

    // the free variables: the values they captured
    Bound bound;
    bound.parameters(def->args);
    bound.body(def->body);
    Read read;
    read.body(def->body);
    Substitute substitute(owner);
    for (std::size_t i = 0; i < proto->upvals.size() && i < fn->upvals.size(); i++) {
        std::string const& var = proto->upvals[i].name;
        NameId             id  = name_id(var);
        rvm::TValue        value = *fn->upvals[i]->v;
        if (var == "__class__") {
            if (in_class != nullptr && value.is_obj() && value.o == in_class) {
                continue;  // the class statement made around the def makes it again
            }
            return fail("the function " + proto->qualname + " uses __class__ outside of its class");
        }
        if (read.names.count(id) == 0) {
            continue;
        }
        if (bound.names.count(id) > 0) {
            return fail("the function " + proto->qualname + " binds its free variable " + var);
        }
        if (value.is_undef()) {
            return fail("the free variable " + var + " of " + proto->qualname + " is not bound");
        }
        ExprNode* expr = expression(value, true, var);
        if (expr == nullptr) {
            return fail("the free variable " + var + " of " + proto->qualname + ": " + reason);
        }
        if (Name* ref = cast<Name>(expr)) {
            if (bound.names.count(name_id(ref->id)) > 0) {
                return fail("the function " + proto->qualname + " binds " + to_std(ref->id));
            }
        }
        substitute.values[id] = expr;
    }
    if (!substitute.values.empty()) {
        substitute.body(def->body);
    }

    // the defaults: their values
    def->args.defaults.clear();
    if (fn->defaults.size() > std::size_t(nargs)) {
        return fail("the function " + proto->qualname + " has more defaults than parameters");
    }
    for (rvm::TValue value: fn->defaults) {
        ExprNode* expr = expression(value, false);
        if (expr == nullptr) {
            return false;
        }
        def->args.defaults.push_back(expr);
    }
    def->args.kw_defaults.clear();
    for (Arg& kwonly: def->args.kwonlyargs) {
        ExprNode* expr = nullptr;
        if (fn->kwdefaults != nullptr) {
            rvm::TValue* value = fn->kwdefaults->table.find(vm.str(to_std(kwonly.arg)));
            if (value != nullptr) {
                expr = expression(*value, false);
                if (expr == nullptr) {
                    return false;
                }
            }
        }
        def->args.kw_defaults.push_back(expr);
    }

    // the annotations: their values, else their source when it makes the same values (it reads
    // no local variable of a function)
    Node* src = source->node;
    clear_annotations(def);
    if (fn->annotations != nullptr) {
        for (rvm::HashTable::Entry const& entry: fn->annotations->table.entries) {
            if (!entry.alive || !entry.key.is<rvm::String>()) {
                continue;
            }
            std::string key  = entry.key.as<rvm::String>()->data;
            std::string kept = reason;
            ExprNode*   expr = expression(entry.value, false);
            if (expr == nullptr) {
                ExprNode* written = source_annotation(src, key);
                if (written == nullptr || source->in_function) {
                    return fail("the annotation of " + key + " of " + proto->qualname + " has no source form");
                }
                reason = kept;
                expr   = copy_expr(written, owner);
            }
            if (key == "return") {
                def->returns = expr;
                continue;
            }
            Arg* param = find_param(def, key);
            if (param == nullptr) {
                return fail("the function " + proto->qualname + " has an annotation of no parameter");
            }
            param->annotation = expr;
        }
    }
    body.push_back(def);

    // what python shows of the function
    std::string actual_name = fn->name.is<rvm::String>() ? str_of(fn->name) : proto->name;
    std::string qualname    = fn->qualname.is<rvm::String>() ? str_of(fn->qualname) : proto->qualname;
    std::string made_qual   = in_class != nullptr ? to_std(class_name) + "." + to_std(name) : to_std(name);
    if (!fn->name.is_undef() && !fn->name.is<rvm::String>()) {
        return fail("the __name__ of " + proto->qualname + " is not a str");
    }
    if (actual_name != to_std(name)) {
        fixup(name, "__name__", str_constant(actual_name), body);
    }
    if (qualname != made_qual) {
        fixup(name, "__qualname__", str_constant(qualname), body);
    }
    if (!fn->doc.is_undef() && !fixup(name, "__doc__", expression(fn->doc, false), body)) {
        return false;
    }
    if (!fn->module.is_undef() && !fixup(name, "__module__", expression(fn->module, false), body)) {
        return false;
    }
    if (fn->dict != nullptr) {
        for (rvm::HashTable::Entry const& entry: fn->dict->table.entries) {
            if (!entry.alive) {
                continue;
            }
            std::string attr = str_of(entry.key);
            if (!is_identifier(attr)) {
                return fail("the function " + proto->qualname + " has an attribute that is not an identifier");
            }
            if (!fixup(name, attr.c_str(), expression(entry.value, false), body)) {
                return false;
            }
        }
    }
    return true;
}

bool Reifier::class_def(rvm::Class* cls, StringRef const& name, Array<StmtNode*>& body) {
    if (vm.metaclass_of(cls) != vm.b.type) {
        return fail("the class " + cls->name + " has a metaclass");
    }
    std::string qualname = cls->qualname.empty() ? cls->name : cls->qualname;
    ClassDef*   def      = make<ClassDef>();
    def->name            = name;
    for (rvm::Class* base: cls->bases) {
        if (base == vm.b.object && cls->bases.size() == 1) {
            break;
        }
        ExprNode* expr = expression(rvm::TValue::object(base), false);
        if (expr == nullptr) {
            return false;
        }
        def->bases.push_back(expr);
    }

    rvm::HashTable& dict  = cls->dict;
    rvm::TValue*    slots = dict.find(vm.str("__slots__"));
    rvm::TValue*    annot = dict.find(vm.str("__annotations__"));
    rvm::TValue*    doc   = dict.find(vm.str("__doc__"));
    if (doc != nullptr && !doc->is_none()) {
        if (!doc->is<rvm::String>()) {
            return fail("the __doc__ of the class " + cls->name + " is not a str");
        }
        std::string text = str_of(*doc);
        def->docstring   = Docstring(String(text.data(), text.size()));
    }

    // the annotations in their order, the entries in theirs: `x: T = v` for an annotated entry,
    // `x: T` for an annotation without value, the other entries before the next annotated one
    std::vector<std::pair<std::string, rvm::TValue>> annotations;
    if (annot != nullptr) {
        if (!annot->is<rvm::Dict>()) {
            return fail("the __annotations__ of the class " + cls->name + " is not a dict");
        }
        for (rvm::HashTable::Entry const& entry: annot->as<rvm::Dict>()->table.entries) {
            if (entry.alive) {
                if (!entry.key.is<rvm::String>() || !is_identifier(str_of(entry.key))) {
                    return fail("an annotation of the class " + cls->name + " is not a name");
                }
                annotations.push_back({str_of(entry.key), entry.value});
            }
        }
    }
    std::vector<std::pair<std::string, rvm::TValue>> entries;
    for (rvm::HashTable::Entry const& entry: dict.entries) {
        if (!entry.alive) {
            continue;
        }
        if (!entry.key.is<rvm::String>()) {
            return fail("the class " + cls->name + " has an attribute that is not a str");
        }
        std::string key = str_of(entry.key);
        if (key == "__module__" || key == "__qualname__" || key == "__doc__" || key == "__annotations__" ||
            key == "__dict__" || key == "__weakref__") {
            continue;
        }
        if (key == "__orig_bases__" || key == "__type_params__" || key == "__parameters__" || key == "__classcell__") {
            return fail("the class " + cls->name + " is generic");
        }
        if (!is_identifier(key)) {
            return fail("the class " + cls->name + " has an attribute that is not an identifier");
        }
        // the slots of __slots__ are made by the class statement
        if (slots != nullptr && entry.value.is<rvm::Member>() && entry.value.as<rvm::Member>()->owner == cls) {
            continue;
        }
        entries.push_back({key, entry.value});
    }

    ClassDef* source = nullptr;
    if (SourceIndex::ClassEntry const* found = sources.find_class(qualname)) {
        if (!found->in_function) {
            source = found->node;
        }
    }
    auto annotation_expr = [&](std::string const& key, rvm::TValue value) -> ExprNode* {
        std::string kept = reason;
        ExprNode*   expr = expression(value, false);
        if (expr != nullptr || source == nullptr) {
            return expr;
        }
        // the annotation as written in the module level class
        for (StmtNode* s: source->body) {
            AnnAssign* ann = cast<AnnAssign>(s);
            Name*      target = ann != nullptr ? cast<Name>(ann->target) : nullptr;
            if (target != nullptr && to_std(target->id) == key) {
                reason = kept;
                return copy_expr(ann->annotation, owner);
            }
        }
        return nullptr;
    };

    auto entry_stmt = [&](std::string const& key, rvm::TValue value) -> bool {
        StringRef attr = identifier(key);
        if (value.is<rvm::Closure>() && made.count(value.o) == 0 && builtin_name(value) == nullptr &&
            module_value_name(value) == nullptr) {
            // a method is not reachable by a module level name: not in `made`
            return function_def(value.as<rvm::Closure>(), attr, cls, name, def->body);
        }
        if ((value.is<rvm::StaticMethod>() || value.is<rvm::ClassMethod>()) && made.count(value.o) == 0) {
            rvm::TValue inner = value.is<rvm::StaticMethod>() ? value.as<rvm::StaticMethod>()->fn
                                                              : value.as<rvm::ClassMethod>()->fn;
            const char* wrapper = value.is<rvm::StaticMethod>() ? "staticmethod" : "classmethod";
            if (inner.is<rvm::Closure>() && made.count(inner.o) == 0 && names.is_builtin(wrapper)) {
                // @staticmethod def f(...) ..., then its names through f.__func__
                // (sema knows what the decorator does to the parameters)
                Array<Decorator> decorators;
                decorators.push_back(Decorator(name_load(identifier(wrapper))));
                through_func = true;
                bool ok      = function_def(inner.as<rvm::Closure>(), attr, cls, name, def->body, decorators);
                through_func = false;
                return ok;
            }
        }
        ExprNode* expr = expression(value, false, key);
        if (expr == nullptr) {
            return false;
        }
        def->body.push_back(assign(name_store(attr), expr));
        return true;
    };

    std::size_t next = 0;  // the next entry
    auto        find_entry = [&](std::string const& key) -> long {
        for (std::size_t i = next; i < entries.size(); i++) {
            if (entries[i].first == key) {
                return long(i);
            }
        }
        return -1;
    };
    for (auto const& annotation: annotations) {
        long at = find_entry(annotation.first);
        if (at >= 0) {
            for (; next < std::size_t(at); next++) {
                if (!entry_stmt(entries[next].first, entries[next].second)) {
                    return false;
                }
            }
            next += 1;
        }
        ExprNode* ann = annotation_expr(annotation.first, annotation.second);
        if (ann == nullptr) {
            return fail("the annotation of " + annotation.first + " of the class " + cls->name + ": " + reason);
        }
        AnnAssign* stmt  = make<AnnAssign>();
        stmt->target     = name_store(identifier(annotation.first));
        stmt->annotation = ann;
        stmt->simple     = 1;
        if (at >= 0) {
            ExprNode* value = expression(entries[at].second, false);
            if (value == nullptr) {
                return false;
            }
            stmt->value = value;
        }
        def->body.push_back(stmt);
    }
    for (; next < entries.size(); next++) {
        if (!entry_stmt(entries[next].first, entries[next].second)) {
            return false;
        }
    }
    if (def->body.empty() && !def->docstring.has_value()) {
        def->body.push_back(make<Pass>());
    }
    body.push_back(def);

    if (cls->name != to_std(name)) {
        fixup(name, "__name__", str_constant(cls->name), body);
    }
    if (qualname != to_std(name)) {
        fixup(name, "__qualname__", str_constant(qualname), body);
    }
    return true;
}

}  // namespace comptime
}  // namespace lython
