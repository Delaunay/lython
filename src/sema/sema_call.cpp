// Sema of the calls: the builtin functions and methods declared by builtins.pyi, the classes and
// the functions of the program
#include "ast/ops.h"
#include "sema/sema.h"
#include "utilities/strings.h"
#include "utilities/helpers.h"
#include "dependencies/fmt.h"

#include "dependencies/formatter.h"

namespace lython {

Arrow* bound_method_arrow(Signature const& sig, TypeParams const& receiver, Node* parent);

static String type_id(TypeExpr* type) {
    Name* name = cast<Name>(type);
    return name != nullptr ? String(str(name->id)) : String();
}

static bool is_integer_name(String const& id) {
    static const char* const names[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "bool", "int"};
    for (const char* n: names) {
        if (id == n) {
            return true;
        }
    }
    return false;
}

static String plural(int count, const char* word) {
    return fmtstr("{} {}{}", count, word, count == 1 ? "" : "s");
}

// the type of the argument a MatchProblem was reported for (nullptr: the call itself)
static TypeExpr* argument_type(Node* node) {
    using CallArg = SemanticAnalyser::CallArg;
    CallArg* arg  = node != nullptr ? dynamic_cast<CallArg*>(node) : nullptr;
    return arg != nullptr ? arg->type : nullptr;
}

// 'a' | 'a' and 'b' | 'a', 'b', and 'c' (python's lists of missing arguments)
static String quoted_list(Array<String> const& names) {
    String out;
    for (std::size_t i = 0; i < names.size(); i++) {
        if (i > 0) {
            out += names.size() == 2 ? " and " : (i + 1 == names.size() ? ", and " : ", ");
        }
        out += "'" + names[i] + "'";
    }
    return out;
}

SemanticAnalyser::CallArgs SemanticAnalyser::call_arguments(Call* n, int depth) {
    CallArgs args;
    for (ExprNode* arg: n->args) {
        if (Starred* star = cast<Starred>(arg)) {
            args.star = true;
            exec(star->value, depth);
            continue;
        }
        args.positional.push_back({arg, exec(arg, depth), StringRef()});
    }
    Array<StringRef> given;
    for (Keyword& kw: n->keywords) {
        if (kw.arg != StringRef()) {
            if (contains(given, kw.arg)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("keyword argument repeated: {}", str(kw.arg)));
            }
            given.push_back(kw.arg);
        }
        TypeExpr* type = exec(kw.value, depth);
        if (kw.arg == StringRef()) {
            args.kwstar = true;  // **kwargs
            continue;
        }
        args.keywords.push_back({kw.value, type, kw.arg});
    }
    return args;
}

// Types
// -----

String SemanticAnalyser::stub_type_name(TypeExpr* type) {
    if (type == nullptr) {
        return String();
    }
    switch (type->kind) {
    case NodeKind::ArrayType: return "list";
    case NodeKind::DictType: return "dict";
    case NodeKind::SetType: return "set";
    case NodeKind::TupleType: return "tuple";
    case NodeKind::Subscript: return protocol_name(type);
    case NodeKind::Name: {
        String id = type_id(type);
        if (id == "bool") {
            return "bool";
        }
        if (is_integer_name(id)) {
            return "int";
        }
        if (id == "f32" || id == "f64") {
            return "float";
        }
        if (id == "str" || id == "bytes" || id == "complex") {
            return id;
        }
        // range (an object type of builtins.pyi)
        if (Name* name = cast<Name>(type)) {
            if (!protocol_name(name).empty()) {
                return protocol_name(name);
            }
        }
        // the user classes shadow nothing here: their instances are typed by their own name
        return String();
    }
    default: return String();
    }
}

TypeParams SemanticAnalyser::receiver_params(TypeExpr* type, StubClass const* cls) {
    TypeParams params;
    if (cls == nullptr || type == nullptr) {
        return params;
    }
    auto param = [&](std::size_t i, TypeExpr* value) {
        if (i < cls->type_params.size()) {
            params.push_back({cls->type_params[i], value});
        }
    };
    switch (type->kind) {
    case NodeKind::ArrayType: param(0, cast<ArrayType>(type)->value); break;
    case NodeKind::SetType: param(0, cast<SetType>(type)->value); break;
    case NodeKind::DictType:
        param(0, cast<DictType>(type)->key);
        param(1, cast<DictType>(type)->value);
        break;
    case NodeKind::TupleType: param(0, element_type(type)); break;
    case NodeKind::Subscript: param(0, protocol_param(type)); break;
    default: break;
    }
    // the parameters of the class not bound by the type (bool has none)
    for (StringRef name: cls->type_params) {
        bool found = false;
        for (auto const& p: params) {
            found = found || p.first == name;
        }
        if (!found) {
            params.push_back({name, nullptr});
        }
    }
    return params;
}

TypeExpr* SemanticAnalyser::stub_instance_type(String const& name, TypeParams const& params, Node* parent) {
    auto param = [&](std::size_t i) -> TypeExpr* { return i < params.size() ? params[i].second : nullptr; };
    if (name == "list") {
        ArrayType* type = parent->new_object<ArrayType>();
        type->value     = param(0);
        return type;
    }
    if (name == "set" || name == "frozenset") {
        SetType* type = parent->new_object<SetType>();
        type->value   = param(0);
        return type;
    }
    if (name == "dict") {
        DictType* type = parent->new_object<DictType>();
        type->key      = param(0);
        type->value    = param(1);
        return type;
    }
    if (name == "tuple") {
        // tuple[T, ...]: a tuple of any length, its elements are all T
        if (params.size() > 0 && params[0].second != nullptr) {
            TupleType* type = parent->new_object<TupleType>();
            type->types.push_back(params[0].second);
            type->variadic = true;
            return type;
        }
        return nullptr;  // tuple(xs): the elements are not known
    }
    if (name == "float") {
        return make_ref(parent, "f64", Type_t());
    }
    if (name == "type") {
        return Type_t();
    }
    return make_ref(parent, name, Type_t());
}

TypeExpr* SemanticAnalyser::elements_of(TypeExpr* type, int depth) {
    if (type == nullptr || depth > 16) {
        return nullptr;
    }
    if (TypeExpr* elt = element_type(type)) {
        return elt;
    }
    if (TypeExpr* param = protocol_param(type)) {
        return param;
    }
    String id = type_id(type);
    if (id == "bytes") {
        return make_ref(type, "int", Type_t());
    }

    // the object types of builtins.pyi (range): what their __iter__ iterates
    String kind = stub_type_name(type);
    if (!kind.empty()) {
        BuiltinStub const& stub = builtin_stub();
        if (Overloads const* iter = stub.find_method(kind, "__iter__")) {
            TypeExpr* returns = substitute((*iter)[0].returns, receiver_params(type, stub.find_class(kind)), type);
            return protocol_param(returns);
        }
        return nullptr;
    }

    // user classes: __iter__ returns an iterator, or the class is its own iterator (__next__)
    ClassDef* cls = find_class(type);
    if (cls == nullptr) {
        return nullptr;
    }
    int iter = cls->get_attribute(StringRef("__iter__"));
    if (iter != -1) {
        FunctionDef* fun = cast<FunctionDef>(cls->attributes[iter].stmt);
        if (fun != nullptr && fun->type != nullptr && fun->type->returns != nullptr) {
            TypeExpr* returns = fun->type->returns;
            // a generator method yields the elements
            if (fun->generator) {
                return returns;
            }
            if (!equal(returns, type)) {
                return elements_of(returns, depth + 1);
            }
        }
    }
    int next = cls->get_attribute(StringRef("__next__"));
    if (next != -1) {
        FunctionDef* fun = cast<FunctionDef>(cls->attributes[next].stmt);
        if (fun != nullptr && fun->type != nullptr) {
            return fun->type->returns;
        }
    }
    return nullptr;
}

// class S(str): the builtin type a user class derives from (its operators, conversions and
// methods are the builtin's unless the class overrides them)
TypeExpr* SemanticAnalyser::builtin_base(ClassDef* cls, int depth) {
    if (cls == nullptr || depth > 32) {
        return nullptr;
    }
    BuiltinStub const& stub = builtin_stub();
    for (ExprNode* base: cls->bases) {
        if (ClassDef* base_cls = find_class(base)) {
            if (base_cls != cls && stub.regular_class(base_cls) == nullptr) {
                if (TypeExpr* found = builtin_base(base_cls, depth + 1)) {
                    return found;
                }
            }
            continue;
        }
        // list[int], dict[str, int]: the generic base
        ExprNode* origin = base;
        if (Subscript* sub = cast<Subscript>(base)) {
            origin = sub->value;
        }
        Name* name = cast<Name>(origin);
        if (name == nullptr) {
            continue;
        }
        String           id  = str(name->id);
        StubClass const* def = stub.find_class(id);
        if (def != nullptr && !def->protocol && def->def != nullptr && stub.regular_class(def->def) == nullptr &&
            id != "object") {
            return stub_instance_type(id, TypeParams(), cls);
        }
        if (BindingEntry const* entry = lookup(name)) {
            if (BuiltinType* builtin = cast<BuiltinType>(entry->value)) {
                return make_ref(cls, str(builtin->name), Type_t());
            }
        }
    }
    return nullptr;
}

// a op b on builtin types the native operators do not cover (complex, bytes, str % x, ...):
// a.__op__(b), else b.__rop__(a), declared in builtins.pyi
bool SemanticAnalyser::stub_binop(
    Node* n, String const& magic, String const& rmagic, TypeExpr* lhs_t, TypeExpr* rhs_t, TypeExpr*& result, int depth) {
    BuiltinStub const& stub = builtin_stub();

    auto try_method = [&](TypeExpr* recv, String const& name, TypeExpr* arg) -> bool {
        String kind = stub_type_name(recv);
        if (kind.empty()) {
            return false;
        }
        Overloads const* methods = stub.find_method(kind, name);
        if (methods == nullptr) {
            return false;
        }
        StubClass const* cls = stub.find_class(kind);
        CallArgs         args;
        args.positional.push_back({nullptr, arg, StringRef()});
        for (Signature const& sig: *methods) {
            TypeParams subst = receiver_params(recv, cls);
            for (StringRef param: sig.type_params) {
                subst.push_back({param, nullptr});
            }
            Array<MatchProblem> problems;
            if (match_signature(sig, args, subst, problems, n, depth)) {
                result = substitute(sig.returns, subst, n);
                return true;
            }
        }
        return false;
    };
    return try_method(lhs_t, magic, rhs_t) || (!rmagic.empty() && try_method(rhs_t, rmagic, lhs_t));
}

// `splice(code)` of the comptime module (docs/comptime.rst "Code builders"): the code it makes
// replaces the statement when the module is compiled, so a class body holding one gets members
// sema does not see. The names are the ones the module level imports of the comptime module bind
// (`from comptime import splice`, `import comptime as ct`), as src/comptime/fold.cpp `scan_imports`
// reads them: a `splice` of the program or of another module is not one
static bool is_splice_call(Call* call, Module* mod) {
    Name*      name  = call != nullptr ? cast<Name>(call->func) : nullptr;
    Attribute* attr  = call != nullptr ? cast<Attribute>(call->func) : nullptr;
    Name*      owner = attr != nullptr && str(attr->attr) == "splice" ? cast<Name>(attr->value) : nullptr;
    if (mod == nullptr || (name == nullptr && owner == nullptr)) {
        return false;
    }
    for (StmtNode* stmt: mod->body) {
        if (Import* imp = cast<Import>(stmt)) {
            for (Alias& alias: imp->names) {
                StringRef bound = alias.asname.has_value() ? alias.asname.value() : alias.name;
                if (owner != nullptr && str(alias.name) == "comptime" && bound == owner->id) {
                    return true;
                }
            }
        }
        ImportFrom* imp = cast<ImportFrom>(stmt);
        if (name != nullptr && imp != nullptr && imp->module.has_value() &&
            str(imp->module.value()) == "comptime" && !(imp->level.has_value() && imp->level.value() > 0)) {
            for (Alias& alias: imp->names) {
                StringRef bound = alias.asname.has_value() ? alias.asname.value() : alias.name;
                if (str(alias.name) == "splice" && bound == name->id) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool SemanticAnalyser::open_class(ClassDef* cls, int depth) {
    if (cls == nullptr || depth > 32) {
        return true;
    }
    BuiltinStub const& stub = builtin_stub();
    if (stub.regular_class(cls) != nullptr) {
        // the builtin classes declare what they have (__getattr__ for the ones sema does not model)
        return cls->get_attribute(StringRef("__getattr__")) != -1;
    }
    if (!cls->decorator_list.empty() || !cls->keywords.empty()) {
        return true;
    }
    if (cls->get_attribute(StringRef("__getattr__")) != -1) {
        return true;
    }
    // __getattribute__ of a class of the program (object's is declared by builtins.pyi)
    int getattribute = cls->get_attribute(StringRef("__getattribute__"));
    if (getattribute != -1) {
        FunctionDef* fun = cast<FunctionDef>(cls->attributes[getattribute].stmt);
        if (fun == nullptr || stub.method_defs.count(fun) == 0) {
            return true;
        }
    }
    // `__init__ = make_init()`: a constructor sema does not see sets the attributes
    for (const char* ctor: {"__init__", "__new__"}) {
        int id = cls->get_attribute(StringRef(ctor));
        StmtNode* stmt = id != -1 ? cls->attributes[id].stmt : nullptr;
        if (stmt != nullptr && (stmt->kind == NodeKind::Assign || stmt->kind == NodeKind::AnnAssign)) {
            return true;
        }
    }
    // `class Point: splice(init(fields))`: the members of the body are made at compile time
    for (StmtNode* stmt: cls->body) {
        if (stmt != nullptr && stmt->kind == NodeKind::Expr &&
            is_splice_call(cast<Call>(cast<Expr>(stmt)->value), own)) {
            return true;
        }
    }
    for (ExprNode* base: cls->bases) {
        ClassDef* base_cls = find_class(base);
        if (base_cls == nullptr || base_cls == cls || open_class(base_cls, depth + 1)) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyser::satisfies(String const& protocol, TypeExpr* actual, int depth) {
    if (actual == nullptr || depth > 16) {
        return true;
    }
    if (is_union(actual)) {
        Array<TypeExpr*> members;
        union_members(actual, members);
        for (TypeExpr* member: members) {
            if (!satisfies(protocol, member, depth + 1)) {
                return false;
            }
        }
        return true;
    }

    BuiltinStub const& stub  = builtin_stub();
    StubClass const*   proto = stub.find_class(protocol);
    if (proto == nullptr) {
        return true;
    }

    // the methods the type has
    auto has = [&](String const& method) -> bool {
        String kind = stub_type_name(actual);
        if (!kind.empty()) {
            return stub.find_method(kind, method) != nullptr;
        }
        if (equal(actual, None_t()) || type_id(actual) == "None") {
            return false;
        }
        ClassDef* cls = find_class(actual);
        if (cls == nullptr) {
            return true;  // a class object, a function, a module, ...: not checked
        }
        // the classes sema does not model (type, super, property, ...): their attributes are
        // unknown, they might have the method of the protocol
        if (StubClass const* regular = stub.regular_class(cls)) {
            if (is_open_class(regular->name)) {
                return true;
            }
        }
        if (open_class(cls)) {
            return true;
        }
        return cls->get_attribute(StringRef(method)) != -1;
    };

    // a sequence (__getitem__) is iterable too
    if (protocol == "Iterable" && has("__getitem__")) {
        return true;
    }
    for (auto const& method: proto->methods) {
        if (!has(method.first)) {
            return false;
        }
    }
    return true;
}

bool SemanticAnalyser::accepts(TypeExpr* expected, TypeExpr* actual, int depth) {
    if (expected == nullptr || actual == nullptr || depth > 32) {
        return true;
    }
    if (is_union(actual)) {
        Array<TypeExpr*> members;
        union_members(actual, members);
        for (TypeExpr* member: members) {
            if (!accepts(expected, member, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    if (is_union(expected)) {
        Array<TypeExpr*> members;
        union_members(expected, members);
        for (TypeExpr* member: members) {
            if (accepts(member, actual, depth + 1)) {
                return true;
            }
        }
        return false;
    }

    String proto = protocol_name(expected);
    if (!proto.empty()) {
        if (!satisfies(proto, actual)) {
            return false;
        }
        TypeExpr* elt = protocol_param(expected);
        return elt == nullptr || accepts(elt, elements_of(actual), depth + 1);
    }

    // Callable: functions, classes, objects with __call__ are not compared in detail
    if (expected->kind == NodeKind::Arrow) {
        // Callable[..., R]: the arguments are not known, only the return type is
        Arrow* e = cast<Arrow>(expected);
        if (e != nullptr && e->variadic && actual->kind == NodeKind::Arrow) {
            TypeExpr* got = cast<Arrow>(actual)->returns;
            if (got == nullptr) {
                return true;  // unknown (a generator, a coroutine, ...)
            }
            return accepts(e->returns, got, depth + 1);
        }
        if (actual->kind == NodeKind::Arrow) {
            return compatible(expected, actual, depth);
        }
        String kind = stub_type_name(actual);
        return kind.empty() || kind == "Iterator" || kind == "Iterable";
    }

    // range(Idx()): an object with __index__ is an integer for the builtins (__float__ a float)
    if (expected->kind == NodeKind::Name) {
        String id = type_id(expected);
        if (id == "int" || id == "f64" || id == "float") {
            if (ClassDef* cls = find_class(actual)) {
                if (cls->get_attribute(StringRef("__index__")) != -1 ||
                    (id != "int" && cls->get_attribute(StringRef("__float__")) != -1)) {
                    return true;
                }
            }
        }
    }

    switch (expected->kind) {
    case NodeKind::ArrayType:
        if (actual->kind == NodeKind::ArrayType) {
            return accepts(cast<ArrayType>(expected)->value, cast<ArrayType>(actual)->value, depth + 1);
        }
        break;
    case NodeKind::SetType:
        if (actual->kind == NodeKind::SetType) {
            return accepts(cast<SetType>(expected)->value, cast<SetType>(actual)->value, depth + 1);
        }
        break;
    case NodeKind::DictType:
        if (actual->kind == NodeKind::DictType) {
            DictType* e = cast<DictType>(expected);
            DictType* a = cast<DictType>(actual);
            return accepts(e->key, a->key, depth + 1) && accepts(e->value, a->value, depth + 1);
        }
        break;
    case NodeKind::TupleType:
        if (actual->kind == NodeKind::TupleType) {
            TupleType* e = cast<TupleType>(expected);
            TupleType* a = cast<TupleType>(actual);
            if (e->variadic && !e->types.empty()) {
                // tuple[T, ...]: a tuple of any length whose elements are all T
                return (a->variadic || accepts(e->types[0], element_type(a), depth + 1));
            }
            if (a->variadic && !a->types.empty()) {
                return accepts(element_type(e), a->types[0], depth + 1);
            }
            if (e->types.size() != a->types.size()) {
                return false;
            }
            for (std::size_t i = 0; i < e->types.size(); i++) {
                if (!accepts(e->types[i], a->types[i], depth + 1)) {
                    return false;
                }
            }
            return true;
        }
        break;
    default: break;
    }
    return compatible(expected, actual);
}

void SemanticAnalyser::unify(TypeExpr* pattern, TypeExpr* actual, TypeParams& subst, int depth) {
    if (pattern == nullptr || actual == nullptr || depth > 32) {
        return;
    }
    switch (pattern->kind) {
    case NodeKind::Name: {
        Name* name = cast<Name>(pattern);
        for (auto& param: subst) {
            if (param.first == name->id) {
                if (param.second == nullptr) {
                    param.second = actual;
                } else if (contains(widenable_params, name->id) && !accepts(param.second, actual)) {
                    // max(S("b"), "a"), sorted([F(2.5), 1]): python compares values of different
                    // types, T is the type that accepts both, or unknown (Any)
                    param.second = accepts(actual, param.second) ? actual : make_ref(actual, "Any", Type_t());
                }
                return;
            }
        }
        return;
    }
    case NodeKind::TypeVarType: {
        // the type variable of the program (def f[T], class C[T]): the parameter is bound by the
        // argument, by its name (the variable of a class and of its method are different nodes
        // of the same name)
        TypeVarType* var = cast<TypeVarType>(pattern);
        for (auto& param: subst) {
            if (param.first == var->name) {
                if (param.second == nullptr) {
                    param.second = actual;
                } else if (contains(widenable_params, var->name) && !accepts(param.second, actual)) {
                    param.second = accepts(actual, param.second) ? actual : make_ref(actual, "Any", Type_t());
                }
                return;
            }
        }
        return;
    }
    case NodeKind::ArrayType:
        if (actual->kind == NodeKind::ArrayType) {
            unify(cast<ArrayType>(pattern)->value, cast<ArrayType>(actual)->value, subst, depth + 1);
        }
        return;
    case NodeKind::SetType:
        if (actual->kind == NodeKind::SetType) {
            unify(cast<SetType>(pattern)->value, cast<SetType>(actual)->value, subst, depth + 1);
        }
        return;
    case NodeKind::DictType:
        if (actual->kind == NodeKind::DictType) {
            unify(cast<DictType>(pattern)->key, cast<DictType>(actual)->key, subst, depth + 1);
            unify(cast<DictType>(pattern)->value, cast<DictType>(actual)->value, subst, depth + 1);
        }
        return;
    case NodeKind::TupleType:
        if (actual->kind == NodeKind::TupleType) {
            TupleType* p = cast<TupleType>(pattern);
            TupleType* a = cast<TupleType>(actual);
            // tuple[T, ...]: T is the type of the elements
            if (p->variadic && !p->types.empty()) {
                unify(p->types[0], element_type(a), subst, depth + 1);
                return;
            }
            if (p->types.size() == a->types.size()) {
                for (std::size_t i = 0; i < p->types.size(); i++) {
                    unify(p->types[i], a->types[i], subst, depth + 1);
                }
            }
        }
        return;
    case NodeKind::Arrow:
        if (actual->kind == NodeKind::Arrow) {
            Arrow* p = cast<Arrow>(pattern);
            Arrow* a = cast<Arrow>(actual);
            if (p->args.size() == a->args.size()) {
                for (std::size_t i = 0; i < p->args.size(); i++) {
                    unify(p->args[i], a->args[i], subst, depth + 1);
                }
            }
            unify(p->returns, a->returns, subst, depth + 1);
        }
        return;
    case NodeKind::Subscript:
        // Iterable[T]: T is the type of the elements
        unify(protocol_param(pattern), elements_of(actual), subst, depth + 1);
        return;
    case NodeKind::BinOp: {
        // T | None: the members that are not None
        Array<TypeExpr*> members;
        union_members(pattern, members);
        for (TypeExpr* member: members) {
            if (!equal(member, None_t())) {
                unify(member, actual, subst, depth + 1);
            }
        }
        return;
    }
    default: return;
    }
}

// Matching
// --------

bool SemanticAnalyser::match_signature(Signature const&     sig,
                                       CallArgs const&      args,
                                       TypeParams&          subst,
                                       Array<MatchProblem>& problems,
                                       Node*                n,
                                       int                  depth) {
    // the parameters this call binds can widen (max(1, 2.5)), not the ones of the receiver
    // (xs.append("a") on a list[i32])
    struct RestoreWidenable {
        Array<StringRef>& slot;
        Array<StringRef>  saved;
        ~RestoreWidenable() { slot = saved; }
    } restore_widenable{widenable_params, widenable_params};
    widenable_params.clear();
    for (auto const& param: subst) {
        if (param.second == nullptr) {
            widenable_params.push_back(param.first);
        }
    }

    std::size_t first = sig.method ? 1 : 0;
    int         npos  = int(args.positional.size());
    int         i     = 0;

    Array<bool>   kw_used(args.keywords.size(), false);
    Array<String> missing_pos;
    Array<String> missing_kw;
    int           min_pos = 0;
    int           max_pos = 0;
    bool          varargs = false;
    StubParam const* kwargs = nullptr;
    bool          ok      = true;

    auto find_kw = [&](StringRef name) -> int {
        for (std::size_t k = 0; k < args.keywords.size(); k++) {
            if (args.keywords[k].name == name) {
                return int(k);
            }
        }
        return -1;
    };

    auto arity = [&](Node* node, String const& message, String const& code) {
        problems.push_back({node, message, true, code});
        ok = false;
    };

    // the type parameters the arguments bound to values of unrelated types: the call is shown
    // against the arrow it would need, not against the parameter that accepted the first of them
    // (the parameters bound while the arguments are matched are added by `bind`)
    Array<StringRef> bound_params;
    auto             note_bound = [&](CallArg const& arg) {
        for (auto& entry: subst) {
            if (entry.second == arg.type && entry.first != StringRef() && !contains(bound_params, entry.first)) {
                bound_params.push_back(entry.first);
            }
        }
    };
    // the parameters of the declaration the arguments bound to values of unrelated types (the
    // report of the call reads it through MatchProblem::bound_params)
    auto bound_param_names = [&]() -> Array<StringRef> {
        Array<StringRef> names;
        for (auto const& param: subst) {
            if (param.second != nullptr && contains(bound_params, param.first) &&
                std::find(names.begin(), names.end(), param.first) == names.end()) {
                names.push_back(param.first);
            }
        }
        return names;
    };
    auto bind = [&](StubParam const& param, CallArg const& arg) {
        // an argument of unknown type does not bind the parameter
        if (param.type == nullptr || arg.type == nullptr) {
            return;
        }
        // an argument whose name sema could not resolve: its NameError is the only error
        if (is_unresolved_type(arg.type)) {
            return;
        }
        unify(param.type, arg.type, subst);
        note_bound(arg);
        TypeExpr* expected = substitute(param.type, subst, n);
        if (expected == nullptr || accepts(expected, arg.type)) {
            return;
        }
        // a type variable the arguments did not bind (f(*xs), f(**kw)): its content is not known,
        // the call is shown against the arrow it would need
        if (TypeVarType* var = cast<TypeVarType>(param.type)) {
            bool bound = false;
            for (auto& entry: subst) {
                bound = bound || entry.first == var->name;
            }
            if (!bound) {
                return;
            }
        }
        String actual = str(arg.type);
        String proto  = protocol_name(expected);
        String message;
        if (proto == "Sized") {
            message = fmtstr("TypeError: object of type '{}' has no len()", actual);
        } else if (proto == "Iterable") {
            message = fmtstr("TypeError: '{}' object is not iterable", actual);
        } else if (proto == "Iterator") {
            message = fmtstr("TypeError: '{}' object is not an iterator", actual);
        } else if (proto == "Hashable") {
            message = fmtstr("TypeError: unhashable type: '{}'", actual);
        } else if (type_id(expected) == "int" && !is_integer_name(type_id(arg.type))) {
            message = fmtstr("TypeError: '{}' object cannot be interpreted as an integer", actual);
        } else {
            message = fmtstr("TypeError: {}() argument '{}' must be `{}`, got `{}`",
                                  sig.name, str(param.name), str(expected), actual);
        }
        problems.push_back({arg.node, message, false, "E-type-incompatible", bound_param_names()});
        ok = false;
    };

    for (std::size_t p = first; p < sig.params.size(); p++) {
        StubParam const& param = sig.params[p];
        switch (param.kind) {
        case ArgumentKind::PosOnly:
        case ArgumentKind::Regular: {
            max_pos += 1;
            min_pos += param.optional ? 0 : 1;
            int kw = param.kind == ArgumentKind::Regular ? find_kw(param.name) : -1;
            if (i < npos) {
                if (kw >= 0) {
                    kw_used[kw] = true;
                    arity(n,
                              fmtstr("TypeError: {}() got multiple values for argument '{}'",
                                     sig.name, str(param.name)),
                              "E-type-arity");
                }
                bind(param, args.positional[i]);
                i += 1;
            } else if (kw >= 0) {
                kw_used[kw] = true;
                bind(param, args.keywords[kw]);
            } else if (!param.optional && !args.star &&
                       !(param.kind == ArgumentKind::Regular && args.kwstar)) {
                missing_pos.push_back(str(param.name));
            }
            break;
        }
        case ArgumentKind::VarArg:
            varargs = true;
            for (; i < npos; i++) {
                bind(param, args.positional[i]);
            }
            break;
        case ArgumentKind::KwOnly: {
            int kw = find_kw(param.name);
            if (kw >= 0) {
                kw_used[kw] = true;
                bind(param, args.keywords[kw]);
            } else if (!param.optional && !args.kwstar) {
                missing_kw.push_back(str(param.name));
            }
            break;
        }
        case ArgumentKind::KwArg: kwargs = &param; break;
        default: break;
        }
    }

    int offset = sig.method ? 1 : 0;  // python counts self in the messages of the methods
    if (i < npos && !varargs) {
        if (sig.builtin) {
            arity(n,
                      fmtstr("TypeError: {} expected at most {}, got {}",
                             sig.name, plural(max_pos, "argument"), npos),
                      "E-type-arity");
        } else if (min_pos == max_pos) {
            arity(n,
                      fmtstr("TypeError: {}() takes {} but {} {} given",
                             sig.name, plural(max_pos + offset, "positional argument"),
                             npos + offset, npos + offset == 1 ? "was" : "were"),
                      "E-type-arity");
        } else {
            arity(n,
                      fmtstr("TypeError: {}() takes from {} to {} positional arguments but {} {} given",
                             sig.name, min_pos + offset, max_pos + offset,
                             npos + offset, npos + offset == 1 ? "was" : "were"),
                      "E-type-arity");
        }
    }
    // f.__defaults__ = (...), f.__kwdefaults__ = {...}, f.__code__ = ...: the program changes
    // the defaults of a function, a missing argument might have one at runtime. The relaxation is
    // for the function the store names, for every user function when the module stores them
    // through a value sema cannot name (an alias, a parameter), and for a call sema did not
    // resolve (no check is lost)
    bool redefaults   = !sig.builtin && (sig.decl == nullptr || defaults_reassigned(sig.decl));
    bool rekwdefaults = redefaults;
    if (!missing_pos.empty() && !redefaults) {
        if (sig.builtin) {
            arity(n,
                      fmtstr("TypeError: {} expected at least {}, got {}",
                             sig.name, plural(min_pos, "argument"), npos),
                      "E-type-arity");
        } else {
            arity(n,
                      fmtstr("TypeError: {}() missing {}: {}",
                             sig.name, plural(int(missing_pos.size()), "required positional argument"),
                             quoted_list(missing_pos)),
                      "E-type-arity");
        }
    }
    for (std::size_t k = 0; k < args.keywords.size(); k++) {
        if (kw_used[k]) {
            continue;
        }
        if (kwargs != nullptr) {
            bind(*kwargs, args.keywords[k]);
        } else {
            arity(args.keywords[k].node,
                      fmtstr("TypeError: {}() got an unexpected keyword argument '{}'",
                             sig.name, str(args.keywords[k].name)),
                      "E-type-arity");
        }
    }
    if (!missing_kw.empty() && !rekwdefaults) {
        arity(n,
                  fmtstr("TypeError: {}() missing {}: {}",
                         sig.name, plural(int(missing_kw.size()), "required keyword-only argument"),
                         quoted_list(missing_kw)),
                  "E-type-arity");
    }
    return ok;
}

TypeExpr* SemanticAnalyser::call_overloads(Call*             n,
                                           Overloads const&  overloads,
                                           CallArgs const&   args,
                                           TypeParams const& receiver,
                                           int               depth) {
    if (overloads.empty()) {
        return nullptr;
    }

    Array<Array<MatchProblem>> all_problems;
    for (Signature const& sig: overloads) {
        TypeParams subst = receiver;
        for (StringRef name: sig.type_params) {
            bool bound = false;
            for (auto const& p: subst) {
                bound = bound || p.first == name;
            }
            if (!bound) {
                subst.push_back({name, nullptr});
            }
        }

        Array<MatchProblem> problems;
        if (match_signature(sig, args, subst, problems, n, depth)) {
            return substitute(sig.returns, subst, n);
        }
        all_problems.push_back(problems);
    }

    // the first declaration the arguments fit (their types do not), else the declarations
    // all reject the number of arguments
    Array<MatchProblem>* report = nullptr;
    for (auto& problems: all_problems) {
        bool arity = false;
        for (auto& p: problems) {
            arity = arity || p.arity;
        }
        if (!arity) {
            report = &problems;
            break;
        }
    }

    // an argument of unknown type is not reported (the errors do not cascade): when every
    // problem of the candidate was one of them the call is not reported at all
    Array<MatchProblem> checked;
    if (report != nullptr) {
        for (MatchProblem const& problem: *report) {
            if (!problem.arity && is_unresolved_type(argument_type(problem.node))) {
                continue;
            }
            checked.push_back(problem);
        }
        if (checked.empty()) {
            return nullptr;
        }
        report = &checked;
    }

    if (report == nullptr && overloads.size() > 1 && overloads[0].builtin) {
        // the range of the numbers of arguments of the declarations
        int  npos    = int(args.positional.size());
        int  min_pos = 1 << 30;
        int  max_pos = 0;
        bool varargs = false;
        for (Signature const& sig: overloads) {
            int lo = 0, hi = 0;
            for (std::size_t p = sig.method ? 1 : 0; p < sig.params.size(); p++) {
                StubParam const& param = sig.params[p];
                if (in(param.kind, ArgumentKind::PosOnly, ArgumentKind::Regular)) {
                    hi += 1;
                    lo += param.optional ? 0 : 1;
                }
                varargs = varargs || param.kind == ArgumentKind::VarArg;
            }
            min_pos = std::min(min_pos, lo);
            max_pos = std::max(max_pos, hi);
        }
        String const& name = overloads[0].name;
        if (npos < min_pos && !args.star) {
            SEMA_ERROR(n, TypeError, fmtstr("TypeError: {} expected at least {}, got {}",
                                                 name, plural(min_pos, "argument"), npos));
            return nullptr;
        }
        if (npos > max_pos && !varargs) {
            SEMA_ERROR(n, TypeError, fmtstr("TypeError: {} expected at most {}, got {}",
                                                 name, plural(max_pos, "argument"), npos));
            return nullptr;
        }
    }
    if (report == nullptr) {
        report = &all_problems[0];
    }
    for (MatchProblem const& problem: *report) {
        if (!problem.arity && is_unresolved_type(argument_type(problem.node))) {
            continue;
        }
        sema_error<TypeError>(problem.node,
                              LOC,
                              std::string(problem.message.c_str()),
                              std::string(problem.code.data(), problem.code.size()));
    }
    return nullptr;
}

// Calls of the program's functions
// --------------------------------

Signature SemanticAnalyser::user_signature(FunctionDef* def, String const& name, bool method) {
    Signature sig;
    sig.name   = name;
    sig.method = method;

    // the type parameters of the function (def f[T]): the call binds them (unify), the arrow of
    // the definition carries the type variables of those names
    for (TypeParam const& param: def->type_params) {
        if (param.kind == TypeParam::TypeVar) {
            sig.type_params.push_back(param.name);
        }
    }

    Arrow* arrow = def->type;
    int    k     = 0;

    // python mangles the private names of a class body: the parameter `__a` of a method of
    // the class A is `_A__a` for the keywords of a call
    String owner;
    auto   found = method_classes.find(def);
    if (found != method_classes.end()) {
        owner = found->second;
        while (!owner.empty() && owner[0] == '_') {
            owner = owner.substr(1);
        }
    }
    def->args.visit([&](ArgumentIter<false> const& iter) {
        StubParam param;
        param.name     = iter.arg.arg;
        String arg     = str(iter.arg.arg);
        if (!owner.empty() && arg.size() > 2 && arg.rfind("__", 0) == 0 &&
            !(arg.size() >= 4 && arg.substr(arg.size() - 2) == "__")) {
            param.name = StringRef("_" + owner + arg);
        }
        param.kind     = iter.kind;
        param.optional = iter.value != nullptr;
        // the arrow has the types of the arguments that are not variadic, in order
        if (!in(iter.kind, ArgumentKind::VarArg, ArgumentKind::KwArg)) {
            if (arrow != nullptr && k < arrow->arg_count()) {
                param.type = arrow->args[k];
            }
            k += 1;
        }
        sig.params.push_back(param);
    });
    // self is the instance (the arrow has the class type, a subclass instance is fine)
    if (method && !sig.params.empty()) {
        sig.params[0].type = nullptr;
    }
    sig.returns = arrow != nullptr ? arrow->returns : nullptr;
    return sig;
}

bool has_decorator(FunctionDef* def, const char* name) {
    for (Decorator const& deco: def->decorator_list) {
        if (Name* id = cast<Name>(deco.expr)) {
            if (str(id->id) == name) {
                return true;
            }
        }
    }
    return false;
}

// the parameters of a class with the binding of the call: `Box[int]` is `[(T, i32)]`, a class
// called without arguments is `[(T, nullptr)]` (the arguments of the call bind it, see
// SemanticAnalyser::class_call). An argument whose name sema could not resolve is not a binding:
// its NameError is the only error of the call
static TypeParams class_type_params(SemanticAnalyser* sema, ClassDef* cls, TypeExpr* params, int depth) {
    TypeParams subst;
    for (TypeParam const& param: cls->type_params) {
        if (param.kind != TypeParam::TypeVar) {
            continue;
        }
        TypeExpr* bound = nullptr;
        if (params != nullptr) {
            TupleExpr* tuple = cast<TupleExpr>(params);
            if (tuple != nullptr && int(subst.size()) < int(tuple->elts.size())) {
                bound = sema->resolve_type(tuple->elts[int(subst.size())], depth + 1);
            } else {
                bound = sema->resolve_type(params, depth + 1);
            }
            if (sema->is_unresolved_type(bound)) {
                bound = nullptr;
            }
        }
        subst.push_back({param.name, bound});
    }
    return subst;
}

TypeExpr* SemanticAnalyser::class_call(Call* n, ClassDef* cls, CallArgs const& args, int depth) {
    BuiltinStub const& stub   = builtin_stub();
    TypeExpr*          result = make_ref(n, str(cls->name), Type_t());

    // the arguments of the subscript of the callee (`Box[int](1)`), nullptr when the class is
    // called by its bare name (`Box(1)`: the arguments of the call bind the parameters)
    TypeExpr* params = nullptr;
    if (Subscript* sub = cast<Subscript>(n->func)) {
        params = sub->slice;
    }

    // type(x) is a class
    if (stub.regular_class(cls) != nullptr && str(cls->name) == "type") {
        result = Type_t();
    }
    if (open_class(cls) && stub.regular_class(cls) == nullptr) {
        return result;
    }

    // __new__ when the class defines one, else __init__ (object's takes no arguments)
    FunctionDef* ctor   = nullptr;
    bool         is_new = false;
    int          new_id = cls->get_attribute(StringRef("__new__"));
    if (new_id != -1) {
        ctor   = cast<FunctionDef>(cls->attributes[new_id].stmt);
        is_new = true;
        // a __new__ of the program returns what it likes (a generator in lib/itertools.py): the
        // call is an instance of the class only when __new__ says so
        Name* returns = ctor != nullptr && ctor->type != nullptr ? cast<Name>(ctor->type->returns)
                                                                 : nullptr;
        if (ctor != nullptr && stub.method_defs.find(ctor) == stub.method_defs.end() &&
            (returns == nullptr || returns->id != cls->name)) {
            result = nullptr;
        }
    }
    int init_id = cls->get_attribute(StringRef("__init__"));
    if (init_id != -1) {
        FunctionDef* init = cast<FunctionDef>(cls->attributes[init_id].stmt);
        bool object_init  = stub.object != nullptr && init != nullptr &&
                           stub.object->get_attribute(StringRef("__init__")) != -1 &&
                           stub.object->attributes[stub.object->get_attribute(StringRef("__init__"))].stmt == init;
        if (!(is_new && object_init)) {
            ctor   = init;
            is_new = false;
        }
    }
    if (ctor == nullptr) {
        return result;
    }

    // python: a class whose only constructor is object's takes no argument (`class Point:
    // x: i32` and `Point(0, 1)` is a TypeError, the annotated fields do not build an instance).
    // The register VM raises the same (`VM::prepare_construct`). The annotated fields of the body
    // are not parameters
    bool object_ctor = stub.object != nullptr && !is_new &&
                       stub.object->get_attribute(StringRef("__init__")) != -1 &&
                       stub.object->attributes[stub.object->get_attribute(StringRef("__init__"))].stmt == ctor;
    if (object_ctor && stub.regular_class(cls) == nullptr) {
        // the constructor can be set from outside the class body (`C.__init__ = init`,
        // `setattr(C, "__init__", init)`, an `__init_subclass__` of a base, ...): python and the
        // register VM accept the call, the report is skipped
        bool stored_ctor = attribute_may_exist(cls, StringRef("__init__")) ||
                           attribute_may_exist(cls, StringRef("__new__"));
        // the name of the class is bound more than once (a class of an `if` / `else`, a
        // redefinition): the class the call builds is not necessarily the one checked. The forward
        // reference of another definition counts (a function body sees the class defined below
        // it), the one of this class is its own binding
        int bound = 0;
        for (int i = int(bindings.bindings.size()) - 1; i >= 0; i--) {
            if (i < bindings.hidden_end && i >= bindings.hidden_begin) {
                i = bindings.hidden_begin;
                continue;
            }
            BindingEntry const& entry = bindings.bindings[i];
            bound += entry.name == cls->name && (!entry.forward || entry.value != cls);
        }
        // a starred argument that is empty is fine, any other argument is a TypeError
        if (!stored_ctor && bound == 1 && (!args.positional.empty() || !args.keywords.empty())) {
            sema_error<TypeError>(n,
                                  LOC,
                                  fmtstr("TypeError: {}() takes no arguments", str(cls->name)).c_str(),
                                  "E-type-arity");
            return nullptr;
        }
        return result;
    }

    // a constructor declared by builtins.pyi (object, the exceptions, ...)
    auto declared = stub.method_defs.find(ctor);
    if (declared != stub.method_defs.end()) {
        Overloads overloads = *declared->second;
        for (Signature& sig: overloads) {
            sig.name = str(cls->name);
        }
        call_overloads(n, overloads, args, TypeParams(), depth);
        return result;
    }

    if (ctor->type == nullptr || has_decorator(ctor, "overload")) {
        return result;
    }
    String    name = fmtstr("{}.{}", str(cls->name), is_new ? "__new__" : "__init__");
    Signature sig  = user_signature(ctor, name, true);
    sig.decl       = ctor;

    // the parameters of the class (class C[T]): the arguments of the subscript of the call bind
    // them, the arguments of an unparameterized call bind them (Box(1) is a Box[i32])
    TypeParams class_params = class_type_params(this, cls, params, depth);
    TypeParams subst        = class_params;
    // the parameters of the constructor itself (def __init__[U](self, x: U)): they are unbound
    // until the arguments bind them
    for (StringRef param: sig.type_params) {
        bool bound = false;
        for (auto& entry: subst) {
            bound = bound || entry.first == param;
        }
        if (!bound) {
            subst.push_back({param, nullptr});
        }
    }
    Array<MatchProblem> problems;
    if (!match_signature(sig, args, subst, problems, n, depth)) {
        for (MatchProblem const& problem: problems) {
            sema_error<TypeError>(problem.node,
                                  LOC,
                                  std::string(problem.message.c_str()),
                                  std::string(problem.code.data(), problem.code.size()));
        }
    }
    // the instance of a generic class keeps the arguments of the call (`Box[int](1)` is a
    // `Box[int]`, `Box(1)` the class the arguments bound). The parameters of the constructor are
    // not arguments of the instance
    if (!class_params.empty()) {
        Array<TypeExpr*> args;
        for (auto const& param: class_params) {
            // an unbound parameter is unknown: the subscript holds the class alone
            if (param.second != nullptr) {
                args.push_back(param.second);
            }
        }
        if (!args.empty()) {
            Subscript* instance = n->new_object<Subscript>();
            instance->value     = make_ref(instance, str(cls->name), Type_t());
            instance->slice     = oneof(args);
            instance->ctx       = ExprContext::Load;
            result              = instance;
        }
    }
    return result;
}

TypeExpr* SemanticAnalyser::builtin_method_call(
    Call* n, TypeExpr* recv, String const& name, CallArgs const& args, int depth) {
    BuiltinStub const& stub = builtin_stub();
    String             kind = stub_type_name(recv);
    Overloads const*   methods = stub.find_method(kind, name);
    if (methods == nullptr) {
        return nullptr;
    }
    StubClass const* cls      = stub.find_class(kind);
    TypeParams       receiver = receiver_params(recv, cls);

    // (1).__lt__("a"), {}.__or__(1): an operator method called directly returns NotImplemented
    // for an operand of another type (no TypeError), the operand is not checked
    static const char* const operators[] = {
        "__add__", "__sub__", "__mul__", "__matmul__", "__truediv__", "__floordiv__", "__mod__",
        "__divmod__", "__pow__", "__lshift__", "__rshift__", "__and__", "__xor__", "__or__",
        "__radd__", "__rsub__", "__rmul__", "__rmatmul__", "__rtruediv__", "__rfloordiv__",
        "__rmod__", "__rdivmod__", "__rpow__", "__rlshift__", "__rrshift__", "__rand__",
        "__rxor__", "__ror__", "__lt__", "__le__", "__gt__", "__ge__", "__eq__", "__ne__"};
    for (const char* op: operators) {
        if (name == op && args.positional.size() == 1 && args.keywords.empty() && !args.star && !args.kwstar) {
            TypeExpr* returns = substitute((*methods)[0].returns, receiver, n);
            return returns != nullptr && type_id(returns) == "bool" ? returns : nullptr;
        }
    }

    // xs = [1]; xs.append("a"): a python list holds anything, the element type sema inferred
    // for a variable without annotation does not restrict what is added to it
    static const char* const mutators[] = {"append", "extend", "insert", "add", "update",
                                           "setdefault", "__setitem__", "remove", "discard"};
    bool mutator = false;
    for (const char* m: mutators) {
        mutator = mutator || name == m;
    }
    if (mutator) {
        Attribute* attr = cast<Attribute>(n->func);
        Name*      var  = attr != nullptr ? cast<Name>(attr->value) : nullptr;
        BindingEntry const* entry = var != nullptr ? lookup(var) : nullptr;
        if (entry == nullptr || !entry->annotated) {
            for (auto& param: receiver) {
                param.second = nullptr;
            }
        }
    }

    // the methods of the base classes have their own parameters (bool uses int's)
    TypeExpr* result = call_overloads(n, *methods, args, receiver, depth);

    // methods returning their own class (int.__abs__ on a i8 is a i8)
    if (result != nullptr && recv->kind == NodeKind::Name && type_id(result) == kind && kind != "bool") {
        return recv;
    }
    return result;
}

// the binding of a call through a name (nullptr when the name is not bound)
static BindingEntry* callee_binding(Bindings& bindings, ExprNode* func) {
    Name* name = cast<Name>(func);
    return name != nullptr ? bindings.find(name->id) : nullptr;
}

// The type of the call of a function whose body was analysed:
//
// * a generator function (`yield` in its body) returns an iterator over what it yields:
//   `generator[T]`, `T` the type of its annotation (`-> T` means "yields T"), an async generator
//   an `Iterator[T]` (sema does not model the async iterators)
// * a coroutine function (`async def`) returns a `coroutine[R]`, awaiting it gives `R`
//
// The annotation says nothing about the yield type when the function is annotated with a
// protocol or an unknown type: the result is the annotation itself. `yields` is the type the
// function yields (nullptr when it is not known: a lambda has no annotation), `annotated` the
// type of the annotation itself.
static TypeExpr* generator_call_result(SemanticAnalyser* sema,
                                       Node*            n,
                                       bool             generator,
                                       bool             async,
                                       TypeExpr*        yields,
                                       TypeExpr*        annotated) {
    if (!generator && !async) {
        return nullptr;
    }
    if (generator) {
        // a protocol annotation (Iterator[T], Iterable[T]) or an unknown one: the annotation is
        // the result, it says nothing about the elements
        if (yields == nullptr || !protocol_name(annotated).empty()) {
            return nullptr;
        }
        TypeExpr* elt = sema->read_result(yields);
        return async ? make_iterator(elt, n) : make_object_type("generator", elt, n);
    }
    return make_object_type("coroutine", sema->read_result(annotated), n);
}

TypeExpr* SemanticAnalyser::call(Call* n, int depth) {
    TypeExpr*          type = exec(n->func, depth);
    CallArgs           args = call_arguments(n, depth);
    BuiltinStub const& stub = builtin_stub();

    // xs.append(x), d.get(k), s.split(), ...
    if (Attribute* attr = cast<Attribute>(n->func)) {
        auto receiver = container_receivers.find(attr);
        if (receiver != container_receivers.end()) {
            return builtin_method_call(n, receiver->second, str(attr->attr), args, depth);
        }
    }

    BindingEntry* entry = callee_binding(bindings, n->func);
    Name*         name  = cast<Name>(n->func);

    if (entry != nullptr) {
        // len(x), print(...), range(a, b), ...
        if (Overloads const* overloads = stub.function(entry->value)) {
            return call_overloads(n, *overloads, args, TypeParams(), depth);
        }

        // str(x), int(x, 16), f64(x): conversion to a native type
        if (BuiltinType* builtin = cast<BuiltinType>(entry->value)) {
            String kind = stub_type_name(make_ref(n, str(builtin->name), Type_t()));
            if (Overloads const* ctor = stub.find_method(kind, "__init__")) {
                Overloads overloads = *ctor;
                for (Signature& sig: overloads) {
                    sig.name = str(name->id);
                }
                call_overloads(n, overloads, args, TypeParams(), depth);
            }
            return make_ref(n, str(builtin->name), Type_t());
        }
    } else if (name != nullptr && type != nullptr && !is_unresolved_type(type)) {
        // list(xs), dict(a=1), set(), tuple(xs), frozenset(xs): the generic aliases
        String           id  = str(name->id);
        StubClass const* cls = stub.find_class(id);
        if (cls != nullptr && !cls->protocol && cls->def != nullptr && stub.regular_class(cls->def) == nullptr) {
            TypeParams params = receiver_params(nullptr, cls);
            for (StringRef param: cls->type_params) {
                params.push_back({param, nullptr});
            }
            if (Overloads const* ctor = stub.find_method(id, "__init__")) {
                // the type parameters are bound by the arguments
                for (Signature const& sig: *ctor) {
                    TypeParams          subst = params;
                    Array<MatchProblem> problems;
                    if (match_signature(sig, args, subst, problems, n, depth)) {
                        return stub_instance_type(id, subst, n);
                    }
                }
                Overloads overloads = *ctor;
                for (Signature& sig: overloads) {
                    sig.name = id;
                }
                call_overloads(n, overloads, args, params, depth);
            }
            return stub_instance_type(id, params, n);
        }
    }

    // a class: construct an instance
    if (type != nullptr && equal(type, Type_t())) {
        ClassDef* cls = nullptr;
        if (entry != nullptr) {
            cls = cast<ClassDef>(entry->value);
        } else if (Subscript* sub = cast<Subscript>(n->func)) {
            // Box[int](2): the class subscripted builds the instance, which keeps the arguments
            cls = find_class(sub);
            if (cls != nullptr) {
                TypeExpr* instance = class_call(n, cls, args, depth);
                Subscript* typed   = cast<Subscript>(resolve_type(sub, depth));
                return typed != nullptr ? typed : instance;
            }
        }
        if (cls != nullptr) {
            return class_call(n, cls, args, depth);
        }
        return nullptr;  // a class sema does not know (a module attribute, type(x)(), ...)
    }

    // a function of the program
    FunctionDef* def    = nullptr;
    bool         method = false;
    String       display;
    if (entry != nullptr) {
        def     = cast<FunctionDef>(entry->value);
        display = str(name->id);
    } else if (Attribute* attr = cast<Attribute>(n->func)) {
        // obj.method(...): the method was resolved on the class of obj
        if (attr->resolved != nullptr) {
            def = cast<FunctionDef>(attr->resolved->stmt);
            if (def != nullptr) {
                // C.method(obj, ...): through the class, self is passed explicitly
                TypeExpr* owner_t  = exec(attr->value, depth);
                bool      on_class = equal(owner_t, Type_t());
                method             = on_class ? is_classmethod(def) : !is_staticmethod(def);
                ClassDef* cls = nullptr;
                if (!on_class) {
                    cls = find_class(owner_t);
                } else if (Name* owner = cast<Name>(attr->value)) {
                    BindingEntry const* found = lookup(owner);
                    cls = found != nullptr ? cast<ClassDef>(found->value) : nullptr;
                }
                display = cls != nullptr ? fmtstr("{}.{}", str(cls->name), str(def->name))
                                         : String(str(def->name));
            }
        }
    }

    // f = deco(f): the call is checked against what the decorator returns (below)
    if (def != nullptr && !transparent_decorators(def)) {
        def = nullptr;
    }

    if (def != nullptr && stub.function(def) == nullptr) {
        Arrow* arrow = def->type;
        if (arrow == nullptr) {
            return nullptr;  // not analysed yet
        }
        // properties are not called (their value is)
        Signature           sig = user_signature(def, display, method);
        sig.decl                   = def;
        // the type parameters of the function (def f[T]): they are unbound until the arguments
        // bind them (match_signature), the result is the return type with those bindings
        TypeParams          subst;
        for (StringRef param: sig.type_params) {
            subst.push_back({param, nullptr});
        }
        Array<MatchProblem> problems;
        bool                arity_ok = true;
        if (!match_signature(sig, args, subst, problems, n, depth)) {
            for (MatchProblem const& problem: problems) {
                arity_ok = arity_ok && !problem.arity;
            }
            if (!arity_ok) {
                for (MatchProblem const& problem: problems) {
                    if (problem.arity) {
                        sema_error<TypeError>(problem.node,
                                              LOC,
                                              std::string(problem.message.c_str()),
                                              std::string(problem.code.data(), problem.code.size()));
                    }
                }
            } else {
                // the types of the arguments: the call is shown as the arrow it would need.
                // An argument whose name sema could not resolve is not shown: the NameError is
                // the only error of the call (the errors do not cascade). An argument of a wrong
                // type is still shown, and so is the call
                bool only_unresolved = true;
                for (CallArg const& arg: args.positional) {
                    if (!is_unresolved_type(arg.type)) {
                        only_unresolved = false;
                    }
                }
                for (CallArg const& kw: args.keywords) {
                    if (!is_unresolved_type(kw.type)) {
                        only_unresolved = false;
                    }
                }
                if (!only_unresolved) {
                    // the type parameters the arguments bound to values of unrelated types (the
                    // call is shown against the arrow it would need, not against the parameter
                    // that accepted the first of them)
                    Array<StringRef> problem_bound_params;
                    for (MatchProblem const& problem: problems) {
                        for (StringRef name: problem.bound_params) {
                            if (std::find(problem_bound_params.begin(), problem_bound_params.end(), name) ==
                                problem_bound_params.end()) {
                                problem_bound_params.push_back(name);
                            }
                        }
                    }
                    Arrow* got   = n->new_object<Arrow>();
                    int    k     = 0;
                    int    npos  = int(args.positional.size());
                    // the type parameters the arguments bound to values of unrelated types: the
                    // call is shown against the arrow it would need, not against the parameter
                    // that accepted the first of them
                    for (std::size_t p = 0; p < sig.params.size(); p++) {
                        StubParam const& param = sig.params[p];
                        if (in(param.kind, ArgumentKind::VarArg, ArgumentKind::KwArg)) {
                            continue;
                        }
                        // the type of the parameter as it was written (a type variable is the
                        // variable itself: the call is shown against the declaration)
                        TypeExpr* written = k < arrow->arg_count() ? arrow->args[k] : nullptr;
                        // the type of the parameter, with the parameters the arguments bound: a
                        // parameter bound to values of unrelated types accepts any of them, the
                        // call is shown against the arrow it would need
                        TypeExpr* expected = substitute(param.type, subst, n);
                        TypeExpr* actual   = k < arrow->arg_count() ? arrow->args[k] : nullptr;
                        int       pos      = int(p) - (method ? 1 : 0);
                        if (method && p == 0) {
                            actual = arrow->args[0];
                        } else if (pos >= 0 && pos < npos && param.kind != ArgumentKind::KwOnly) {
                            actual = args.positional[pos].type;
                        } else {
                            for (CallArg const& kw: args.keywords) {
                                if (kw.name == param.name) {
                                    actual = kw.type;
                                }
                            }
                        }
                        // a type parameter that accepted another value of the call is not the one
                        // the call is wrong about (f(1, "a"): `x` took the i32)
                        if (expected != nullptr && !problem_bound_params.empty() &&
                            std::find(problem_bound_params.begin(), problem_bound_params.end(), param.name) !=
                                problem_bound_params.end() &&
                            !accepts(expected, actual)) {
                            actual = nullptr;
                        }
                        // a type variable the arguments did not bind: unknown, not the variable
                        if (TypeVarType* var = cast<TypeVarType>(written)) {
                            bool bound = false;
                            for (auto& entry: subst) {
                                bound = bound || entry.first == var->name;
                            }
                            if (!bound) {
                                actual = nullptr;
                            }
                        }
                        got->args.push_back(actual);
                        k += 1;
                    }
                    // the call is shown against the arrow it would need, the parameters the
                    // arguments bound (f(1, "a") against (i32, i32) -> i32)
                    got->returns = substitute(arrow->returns, subst, n);
                    SEMA_ERROR(n, TypeError, n, got, n->func, arrow, LOC);
                }
            }
        } else if (rewrite_calls && !method && entry != nullptr && !args.star && !args.kwstar) {
            // positional arguments in the order of the declaration (tree evaluator)
            reorder_arguments(n, def);
        }

        // the result of a generator / coroutine function, see generator_call_result
        if (TypeExpr* result = generator_call_result(this, n, def->generator, def->async,
                                                    arrow->returns, arrow->returns)) {
            return result;
        }
        // def f[T](x: T) -> T: the call is the return type of the declaration, with the type
        // parameters the arguments bound (f(1) is an i32, f("a") a str)
        return read_result(substitute(arrow->returns, subst, n));
    }

    // a generator lambda called through a name (or through any value): its arrow is the arrow
    // sema made from its body, whose `returns` is empty because the body yields. The arguments
    // are checked by the call of a function value below (the arity, the keyword arguments, the
    // types), only the result is replaced: a call of a generator function is `generator[Any]`,
    // a lambda has no annotation so the elements it yields are unknown
    TypeExpr* result = nullptr;
    if (Lambda* lam = cast<Lambda>(n->func)) {
        if (lam->generator) {
            result = make_object_type("generator", make_any(n), n);
        }
    } else if (type != nullptr && !is_unresolved_type(type)) {
        if (Arrow* arrow = cast<Arrow>(type)) {
            Lambda* lam = cast<Lambda>(arrow->lambda);
            if (lam != nullptr && lam->generator) {
                result = make_object_type("generator", make_any(n), n);
            }
        }
    }

    // an object with __call__
    bool known = type != nullptr && !is_unresolved_type(type);
    if (ClassDef* cls = known ? find_class(type) : nullptr) {
        int call_id = cls->get_attribute(StringRef("__call__"));
        if (call_id != -1) {
            FunctionDef* fun = cast<FunctionDef>(cls->attributes[call_id].stmt);
            return fun != nullptr && fun->type != nullptr ? read_result(fun->type->returns) : nullptr;
        }
        if (!open_class(cls)) {
            SEMA_ERROR(n,
                       TypeError,
                       fmtstr("TypeError: '{}' object is not callable", str(cls->name)),
                       "E-type-not-callable");
        }
        return nullptr;
    }

    // a function value (an argument, a variable, a lambda): Callable[[A, B], R]
    if (Arrow* arrow = known ? cast<Arrow>(type) : nullptr) {
        // Callable[..., R]: any number of arguments of any type
        if (arrow->variadic) {
            return read_result(arrow->returns);
        }
        // the arrow of a function of the program knows its optional arguments and its
        // keyword only ones (Arrow::defaults, Arrow::kwonly), whether it takes *args and
        // **kwargs (the `*` and `**` entries of Arrow::defaults)
        auto is_kwonly = [&](int i) {
            return i < int(arrow->kwonly.size()) && arrow->kwonly[i];
        };
        auto takes_kw = [&]() { return arrow->defaults.count(StringRef("**")) > 0; };
        // the slot of a parameter, or -1 when the name is not one of them
        auto slot_of = [&](StringRef name) {
            for (int i = 0; i < arrow->arg_count(); i++) {
                if (i < int(arrow->names.size()) && arrow->names[i] == name) {
                    return i;
                }
            }
            return -1;
        };
        // the parameters that can be given by position, in the order of the declaration: the
        // keyword only ones are given by name, the ones that take any argument (`*`, `**`) are
        // not parameters of the signature
        Array<int> pos_slots;
        for (int i = 0; i < arrow->arg_count(); i++) {
            if (!is_kwonly(i)) {
                pos_slots.push_back(i);
            }
        }
        int npos_params = int(pos_slots.size());
        int given = int(args.positional.size());
        // the arguments the call must have: the ones without a default, given by position
        // (the keyword only ones are given by name) or by keyword
        Array<String> missing_pos;
        Array<String> missing_kw;
        // the arguments of the signature the call gives, by position or by keyword; the
        // keyword arguments are bound by name, a keyword that is given twice is an error
        int  nparams = arrow->arg_count();
        Array<char> taken(Array<char>(nparams, 0));
        Array<char> twice(Array<char>(nparams, 0));
        Array<int>  pos_slot(Array<int>(given, -1));
        for (int j = 0; j < given; j++) {
            // a positional argument goes to the parameter that takes it; the ones after the
            // parameters that take them (a keyword only argument is never given by position)
            // have nowhere to go
            int slot = j < npos_params ? pos_slots[j] : -1;
            pos_slot[j] = slot;
            if (slot >= 0 && slot < nparams) {
                twice[slot] = taken[slot];
                taken[slot] = 1;
            }
        }
        for (CallArg const& kw: args.keywords) {
            int slot = slot_of(kw.name);
            if (slot >= 0 && slot < nparams) {
                twice[slot] = taken[slot];
                taken[slot] = 1;
            }
        }
        // the positional arguments the call must have (f(*xs) might give them), in the
        // order of the declaration; the keyword only ones are given by name
        int nfree = 0;
        if (!args.star) {
            for (int i = 0; i < arrow->arg_count(); i++) {
                if (is_kwonly(i)) {
                    continue;
                }
                if (!taken[i] && arrow->defaults.count(arrow->names[i]) == 0) {
                    missing_pos.push_back(str(arrow->names[i]));
                }
                if (!taken[i]) {
                    nfree++;
                }
            }
            // too many positional arguments: the ones after the parameters that take them
            // have nowhere to go
            if (arrow->defaults.count(StringRef("*")) == 0 && given > npos_params && nfree == 0) {
                SEMA_ERROR(n,
                           TypeError,
                           fmtstr("TypeError: {}() takes {} but {} {} given",
                                  str(n->func), plural(npos_params, "positional argument"), given,
                                  given == 1 ? "was" : "were"),
                           "E-type-arity");
            }
        }
        // the keyword arguments: a name that is not one of them goes to **kwargs, one that
        // is given twice (by position and by keyword, or twice by keyword) is an error
        for (CallArg const& kw: args.keywords) {
            int slot = slot_of(kw.name);
            if (slot == -1 && !takes_kw()) {
                SEMA_ERROR(n,
                           TypeError,
                           fmtstr("TypeError: {}() got an unexpected keyword argument '{}'",
                                  str(n->func), str(kw.name)),
                           "E-type-arity");
                break;
            }
        }
        for (int i = 0; i < arrow->arg_count(); i++) {
            if (twice[i]) {
                SEMA_ERROR(n,
                           TypeError,
                           fmtstr("TypeError: {}() got multiple values for argument '{}'",
                                  str(n->func), str(arrow->names[i])),
                           "E-type-arity");
                break;
            }
        }
        // the keyword only arguments without a default (f(**kw) might give them)
        if (!args.kwstar) {
            for (int i = 0; i < arrow->arg_count(); i++) {
                if (i >= int(arrow->names.size())) {
                    break;  // **kwargs: any name
                }
                if (is_kwonly(i) && !taken[i] && arrow->defaults.count(arrow->names[i]) == 0) {
                    missing_kw.push_back(str(arrow->names[i]));
                }
            }
        }
        if (!missing_pos.empty()) {
            SEMA_ERROR(n,
                       TypeError,
                       fmtstr("TypeError: {}() missing {}: {}",
                              str(n->func), plural(int(missing_pos.size()), "required positional argument"),
                              quoted_list(missing_pos)),
                       "E-type-arity");
        }
        if (!missing_kw.empty()) {
            SEMA_ERROR(n,
                       TypeError,
                       fmtstr("TypeError: {}() missing {}: {}",
                              str(n->func), plural(int(missing_kw.size()), "required keyword-only argument"),
                              quoted_list(missing_kw)),
                       "E-type-arity");
        }
        // the types of the arguments: the call is shown as the arrow it would need. The
        // arguments that are not given (they have a default, or the call does not give
        // them) are unknown, the ones that are not bound at all (f(**kw), f(*xs)) as well
        Arrow* got = n->new_object<Arrow>();
        for (int i = 0; i < arrow->arg_count(); i++) {
            TypeExpr* actual = nullptr;
            for (int j = 0; j < given; j++) {
                if (pos_slot[j] == i) {
                    actual = args.positional[j].type;
                }
            }
            for (CallArg const& kw: args.keywords) {
                if (slot_of(kw.name) == i) {
                    actual = kw.type;
                }
            }
            got->args.push_back(actual);
        }
        got->returns = read_result(arrow->returns);
        if (!compatible(arrow, got)) {
            SEMA_ERROR(n, TypeError, n, got, n->func, arrow, LOC);
        }
        // a generator lambda yields: the call is a generator, not the type of its body
        return result != nullptr ? result : read_result(arrow->returns);
    }

    // values that cannot be called: numbers, strings, containers, modules
    if (known) {
        String kind = stub_type_name(type);
        bool   none = equal(type, None_t()) || type_id(type) == "None";
        if ((!kind.empty() && kind != "Iterator" && kind != "Iterable") || none || equal(type, lython::Module_t())) {
            String shown = !kind.empty() ? kind : String(none ? "NoneType" : "module");
            SEMA_ERROR(n, TypeError, fmtstr("TypeError: '{}' object is not callable", shown),
                      "E-type-not-callable");
        }
    }
    return nullptr;
}

}  // namespace lython
