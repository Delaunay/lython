#include "sema/builtin_stub.h"
#include "ast/ops.h"
#include "lexer/buffer.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "utilities/strings.h"
#include "utilities/helpers.h"
#include "dependencies/fmt.h"

#include "dependencies/formatter.h"

namespace lython {

// the builtin objects whose class is not a builtin name: their values are typed by the name of
// the class of the stub (`range`, `generator[T]`)
static const char* const object_type_names[] = {
    "range", "generator", "coroutine", "dict_keys", "dict_items", "dict_values", "ellipsis",
};

bool is_object_type(String const& name) {
    for (const char* n: object_type_names) {
        if (name == n) {
            return true;
        }
    }
    return false;
}

// the classes sema does not model: builtins.pyi declares `__getattr__ -> Any` on them, every
// attribute they answer is of unknown type
static const char* const open_class_names[] = {
    "type", "super", "property", "staticmethod", "classmethod", "bytearray", "memoryview", "slice",
};

bool is_open_class(String const& name) {
    for (const char* n: open_class_names) {
        if (name == n) {
            return true;
        }
    }
    return false;
}

// The classes of the stub that describe the builtin types: they are not bound as names
// (list, dict, set, tuple, frozenset are the generic aliases of the container types,
// int, float, ... are native types, range, generator, ... the object types)
static bool is_type_class(String const& name) {
    static const char* const names[] = {
        "int", "bool", "float", "complex", "str", "bytes", "list", "tuple", "dict", "set", "frozenset",
    };
    for (const char* n: names) {
        if (name == n) {
            return true;
        }
    }
    return is_object_type(name);
}

// the protocols of the stub (classes deriving from Protocol)
static const char* const protocol_names[] = {"Iterable", "Iterator", "Sized", "Hashable"};

static bool is_protocol(StringView name) {
    for (const char* n: protocol_names) {
        if (name == n) {
            return true;
        }
    }
    return false;
}

bool is_protocol_type(String const& name) {
    return is_protocol(name);
}

String protocol_name(TypeExpr* type) {
    if (Subscript* sub = cast<Subscript>(type)) {
        type = sub->value;
    }
    if (Name* name = cast<Name>(type)) {
        StringView id = name->id;
        if (is_protocol(id) || is_object_type(String(id))) {
            return String(id);
        }
    }
    return String();
}

TypeExpr* make_object_type(const char* name, TypeExpr* param, Node* parent) {
    Subscript* sub = parent->new_object<Subscript>();
    Name*      cls = parent->new_object<Name>();
    cls->id        = StringRef(name);
    cls->ctx       = ExprContext::Load;
    sub->value     = cls;
    sub->slice     = param;
    sub->ctx       = ExprContext::Load;
    return sub;
}

TypeExpr* protocol_param(TypeExpr* type) {
    Subscript* sub = cast<Subscript>(type);
    if (sub == nullptr || protocol_name(type).empty()) {
        return nullptr;
    }
    return sub->slice;
}

TypeExpr* make_iterator(TypeExpr* elt, Node* parent) {
    Subscript* sub = parent->new_object<Subscript>();
    Name*      it  = parent->new_object<Name>();
    it->id         = StringRef("Iterator");
    it->ctx        = ExprContext::Load;
    sub->value     = it;
    sub->slice     = elt;
    sub->ctx       = ExprContext::Load;
    return sub;
}

bool is_union(TypeExpr* type) {
    BinOp* op = cast<BinOp>(type);
    return op != nullptr && op->op == BinaryOperator::BitOr;
}

void union_members(TypeExpr* type, Array<TypeExpr*>& out) {
    if (is_union(type)) {
        BinOp* op = cast<BinOp>(type);
        union_members(op->left, out);
        union_members(op->right, out);
        return;
    }
    out.push_back(type);
}

TypeExpr* make_union(Array<TypeExpr*> const& types, Node* parent) {
    Array<TypeExpr*> members;
    for (TypeExpr* type: types) {
        Array<TypeExpr*> flat;
        union_members(type, flat);
        for (TypeExpr* member: flat) {
            // a member of unknown type: the union is unknown
            if (member == nullptr) {
                return nullptr;
            }
            bool seen = false;
            for (TypeExpr* other: members) {
                seen = seen || equal(other, member);
            }
            if (!seen) {
                members.push_back(member);
            }
        }
    }
    if (members.empty()) {
        return nullptr;
    }
    TypeExpr* result = members[0];
    for (std::size_t i = 1; i < members.size(); i++) {
        BinOp* op = parent->new_object<BinOp>();
        op->op    = BinaryOperator::BitOr;
        op->left  = result;
        op->right = members[i];
        result    = op;
    }
    return result;
}

static bool lookup_param(TypeParams const& params, StringRef name, TypeExpr*& out) {
    for (auto const& param: params) {
        if (param.first == name) {
            out = param.second;
            return true;
        }
    }
    return false;
}

TypeExpr* substitute(TypeExpr* type, TypeParams const& params, Node* parent) {
    if (type == nullptr) {
        return nullptr;
    }

    switch (type->kind) {
    case NodeKind::Name: {
        Name*     name  = cast<Name>(type);
        TypeExpr* bound = nullptr;
        if (lookup_param(params, name->id, bound)) {
            // a parameter bound to values of unrelated types (unify): unknown
            Name* any = cast<Name>(bound);
            if (any != nullptr && StringView(any->id) == "Any") {
                return nullptr;
            }
            return bound;
        }
        if (StringView(name->id) == "Any") {
            return nullptr;
        }
        return type;
    }
    case NodeKind::ArrayType: {
        ArrayType* array = cast<ArrayType>(type);
        TypeExpr*  value = substitute(array->value, params, parent);
        if (value == array->value) {
            return type;
        }
        ArrayType* result = parent->new_object<ArrayType>();
        result->value     = value;
        return result;
    }
    case NodeKind::SetType: {
        SetType*  set   = cast<SetType>(type);
        TypeExpr* value = substitute(set->value, params, parent);
        if (value == set->value) {
            return type;
        }
        SetType* result = parent->new_object<SetType>();
        result->value   = value;
        return result;
    }
    case NodeKind::DictType: {
        DictType* dict  = cast<DictType>(type);
        TypeExpr* key   = substitute(dict->key, params, parent);
        TypeExpr* value = substitute(dict->value, params, parent);
        if (key == dict->key && value == dict->value) {
            return type;
        }
        DictType* result = parent->new_object<DictType>();
        result->key      = key;
        result->value    = value;
        return result;
    }
    case NodeKind::TupleType: {
        TupleType*       tuple = cast<TupleType>(type);
        Array<TypeExpr*> types;
        bool             changed = false;
        for (TypeExpr* elt: tuple->types) {
            types.push_back(substitute(elt, params, parent));
            changed = changed || types.back() != elt;
        }
        if (!changed && !tuple->variadic) {
            return type;
        }
        TupleType* result = parent->new_object<TupleType>();
        result->types     = types;
        result->variadic  = tuple->variadic;
        return result;
    }
    case NodeKind::Arrow: {
        Arrow*           arrow = cast<Arrow>(type);
        Array<TypeExpr*> args;
        bool             changed = false;
        for (TypeExpr* arg: arrow->args) {
            args.push_back(substitute(arg, params, parent));
            changed = changed || args.back() != arg;
        }
        TypeExpr* returns = substitute(arrow->returns, params, parent);
        changed           = changed || returns != arrow->returns;
        if (!changed) {
            return type;
        }
        Arrow* result    = parent->new_object<Arrow>();
        result->args     = args;
        result->names    = arrow->names;
        result->defaults = arrow->defaults;
        result->kwonly   = arrow->kwonly;
        result->returns  = returns;
        result->variadic = arrow->variadic;
        return result;
    }
    case NodeKind::BinOp: {
        if (!is_union(type)) {
            return type;
        }
        Array<TypeExpr*> members;
        union_members(type, members);
        bool changed = false;
        for (TypeExpr*& member: members) {
            TypeExpr* sub = substitute(member, params, parent);
            changed       = changed || sub != member;
            member        = sub;
        }
        return changed ? make_union(members, parent) : type;
    }
    case NodeKind::Subscript: {
        // Iterable[T], Iterator[T]
        Subscript* sub = cast<Subscript>(type);
        if (protocol_name(type).empty()) {
            return type;
        }
        TypeExpr* param = substitute(sub->slice, params, parent);
        if (param == sub->slice) {
            return type;
        }
        Subscript* result = parent->new_object<Subscript>();
        result->value     = sub->value;
        result->slice     = param;
        result->ctx       = ExprContext::Load;
        return result;
    }
    default: return type;
    }
}

// Stub
// ----

static void analyse_class(BuiltinStub& stub, SemanticAnalyser& sema, StubClass* entry);

// a class is analysed by the first lookup of it, by whichever thread asks for it first: the
// analyser of the stub is shared by every analysis of the process, so the declarations of one
// class are made once, under the lock
static bool analyse_entry(BuiltinStub& stub, StubClass* entry) {
    std::lock_guard<std::recursive_mutex> lock(stub.mutex);
    if (entry->ready.load(std::memory_order_acquire)) {
        return false;
    }
    analyse_class(stub, *stub.stub_sema, entry);
    return true;
}

// the class a node of the stub belongs to (the ClassDef of its tree), nullptr when it is not a
// node of the stub
static ClassDef const* stub_class_of(Node const* node) {
    for (GCObject const* obj = node; obj != nullptr; obj = obj->get_gc_parent()) {
        if (obj == builtin_stub().module) {
            return nullptr;
        }
        if (ClassDef const* cls = cast<ClassDef>(const_cast<Node*>(static_cast<Node const*>(obj)))) {
            return cls;
        }
    }
    return nullptr;
}

StubClass const* BuiltinStub::find_class(String const& name) const {
    // the entry is made at parse time: reading it needs no lock, only analysing the class does
    auto found = classes.find(name);
    if (found == classes.end() || found->second == nullptr) {
        return nullptr;
    }
    // an acquire load: when the class is published, the declarations made before it are visible
    return found->second->ready.load(std::memory_order_acquire) ? found->second : ensure(name);
}

Overloads const* BuiltinStub::find_method(String const& cls, String const& name) const {
    StubClass const* stub = find_class(cls);
    for (int depth = 0; stub != nullptr && depth < 16; depth++) {
        auto found = stub->methods.find(name);
        if (found != stub->methods.end()) {
            return &found->second;
        }
        // `__hash__: None`: the class removes the method of its base
        if (stub->attributes.find(name) != stub->attributes.end()) {
            return nullptr;
        }
        // the stub classes have one base at most (bool(int), frozenset(set)), every class
        // derives from object
        StubClass const* base = nullptr;
        for (String const& base_name: stub->bases) {
            base = find_class(base_name);
            if (base != nullptr) {
                break;
            }
        }
        if (base == nullptr && stub->name != "object" && !stub->protocol) {
            base = find_class("object");
        }
        stub = base;
    }
    return nullptr;
}

bool BuiltinStub::find_attribute(String const& cls, String const& name, TypeExpr*& type) const {
    StubClass const* stub = find_class(cls);
    for (int depth = 0; stub != nullptr && depth < 16; depth++) {
        auto found = stub->attributes.find(name);
        if (found != stub->attributes.end()) {
            type = found->second;
            return true;
        }
        StubClass const* base = nullptr;
        for (String const& base_name: stub->bases) {
            base = find_class(base_name);
            if (base != nullptr) {
                break;
            }
        }
        stub = base;
    }
    return false;
}

Overloads const* BuiltinStub::function(Node const* def) const {
    if (def == nullptr || def->kind != NodeKind::FunctionDef) {
        return nullptr;
    }
    auto found = function_defs.find(static_cast<FunctionDef const*>(def));
    if (found == function_defs.end()) {
        return nullptr;
    }
    auto overloads = functions.find(found->second);
    return overloads != functions.end() ? &overloads->second : nullptr;
}

StubClass const* BuiltinStub::regular_class(Node const* def) const {
    if (def == nullptr || def->kind != NodeKind::ClassDef) {
        return nullptr;
    }
    auto found = class_defs.find(static_cast<ClassDef const*>(def));
    return found != class_defs.end() ? ensure(found->second) : nullptr;
}

StubClass const* BuiltinStub::ensure(String const& name) const {
    auto found = classes.find(name);
    if (found == classes.end() || found->second == nullptr) {
        return nullptr;
    }
    StubClass* entry = found->second;
    if (entry->ready.load(std::memory_order_acquire)) {
        return entry;
    }
    analyse_entry(const_cast<BuiltinStub&>(*this), entry);
    return entry;
}

StubClass const* BuiltinStub::ensure(ClassDef const* def) const {
    if (def == nullptr || def->kind != NodeKind::ClassDef) {
        return nullptr;
    }
    auto found = class_defs.find(static_cast<ClassDef const*>(def));
    return found != class_defs.end() ? ensure(found->second) : nullptr;
}

StubClass const* BuiltinStub::ensure(StubClass const* entry) const {
    return entry != nullptr ? ensure(entry->name) : nullptr;
}

// the overloads of a method of a class of the stub, read without the lock of the stub: the key is
// in the table from the parse, its value from the analysis of the class. A reader sees either one
// (nullptr: the class is not analysed yet) or the other, never a table being rehashed, because the
// keys are all made before the first analysis of the stub (declare_class) and only the values are
// written after that (analyse_class)
Overloads const* BuiltinStub::overloads_of(FunctionDef const* def) const {
    if (def == nullptr || def->kind != NodeKind::FunctionDef) {
        return nullptr;
    }
    auto found = method_defs.find(static_cast<FunctionDef const*>(def));
    return found != method_defs.end() ? found->second : nullptr;
}

// the overloads of a method of a class of the stub, the class analysed when it is not yet
Overloads const* BuiltinStub::overloads_of(FunctionDef const* def) {
    Overloads const* overloads = const_cast<BuiltinStub const*>(this)->overloads_of(def);
    if (overloads == nullptr) {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        overloads                           = overloads_of(def);
        ClassDef const* cls                  = stub_class_of(def);
        if (overloads == nullptr && cls != nullptr && class_defs.count(cls)) {
            // the class is a class of the stub but its declarations are not made yet
            ensure(cls);
            overloads = overloads_of(def);
        }
    }
    return overloads;
}

// Loading
// -------

static TypeParams unbound(Array<StringRef> const& names) {
    TypeParams params;
    for (StringRef name: names) {
        params.push_back({name, nullptr});
    }
    return params;
}

static Signature make_signature(SemanticAnalyser&       sema,
                                FunctionDef*            def,
                                StubClass const*        cls,
                                Array<StringRef> const& class_params) {
    Signature sig;
    sig.name        = cls != nullptr ? cls->name + "." + str(def->name) : String(str(def->name));
    sig.builtin     = true;
    sig.type_params = class_params;
    for (TypeParam const& param: def->type_params) {
        sig.type_params.push_back(param.name);
    }

    // the type parameters are types in the annotations
    Scope scope(sema.bindings);
    for (StringRef param: sig.type_params) {
        sema.bindings.add(param, nullptr, Type_t());
    }

    TypeParams any;  // substitute: Any is unknown
    // the annotations of the declarations of a class of builtins.pyi: a name sema cannot resolve
    // is an unknown type, not an error. The classes are analysed one at a time, by the first
    // lookup of each (`Exception(BaseException)`: BaseException may not be analysed yet), and the
    // errors of the annotations are dropped so the stub does not report them
    auto resolve = [&](SemanticAnalyser& sema, ExprNode* annotation) -> TypeExpr* {
        TypeExpr* type = sema.resolve_type_quiet(annotation, 0);
        if (!sema.is_type_quiet(type, 0, LOC)) {
            return nullptr;
        }
        return substitute(type, any, def);
    };

    def->args.visit([&](ArgumentIter<false> const& iter) {
        StubParam param;
        param.name     = iter.arg.arg;
        param.kind     = iter.kind;
        param.optional = iter.value != nullptr;
        if (iter.arg.annotation.has_value()) {
            param.type = resolve(sema, iter.arg.annotation.value());
        }
        sig.params.push_back(param);
    });

    sig.decl = def;

    if (def->returns.has_value()) {
        sig.returns = resolve(sema, def->returns.value());
    }

    // methods take self (or cls) first; the others (int.from_bytes) are called on the class
    if (cls != nullptr && !sig.params.empty()) {
        String first = str(sig.params[0].name);
        sig.method   = first == "self" || first == "cls";
    }
    return sig;
}

// the arrow of a declaration (the type of the value `len`, `xs.append`): positional arguments
static Arrow* signature_arrow(Signature const& sig, Node* parent, bool bound) {
    Arrow*     arrow  = parent->new_object<Arrow>();
    TypeParams params = unbound(sig.type_params);
    for (std::size_t i = (bound && sig.method) ? 1 : 0; i < sig.params.size(); i++) {
        StubParam const& param = sig.params[i];
        if (in(param.kind, ArgumentKind::PosOnly, ArgumentKind::Regular)) {
            arrow->names.push_back(param.name);
            arrow->args.push_back(substitute(param.type, params, parent));
        }
    }
    arrow->returns = substitute(sig.returns, params, parent);
    return arrow;
}

static bool has_overload_decorator(FunctionDef* def) {
    for (Decorator const& deco: def->decorator_list) {
        if (Name* name = cast<Name>(deco.expr)) {
            if (str(name->id) == "overload") {
                return true;
            }
        }
    }
    return false;
}

// `Any` is unknown in the types sema built for the regular classes of the stub
static void strip_any(ClassDef* cls) {
    TypeParams none;
    for (ClassDef::Attr& attr: cls->attributes) {
        attr.type = substitute(attr.type, none, cls);
        if (FunctionDef* fun = cast<FunctionDef>(attr.stmt)) {
            if (fun->type != nullptr) {
                Arrow* arrow = fun->type;
                for (auto& arg: arrow->args) {
                    arg = substitute(arg, none, cls);
                }
                arrow->returns = substitute(arrow->returns, none, cls);
            }
        }
    }
}

// the declarations of one class: its body is analysed like the body of a class of a program (the
// user classes inherit its attributes), then the signature of every method and the type of every
// attribute. Called once per class, by the first lookup of it (BuiltinStub::ensure), under the
// lock of the stub, by the analyser of the stub.
static void analyse_class(BuiltinStub& stub, SemanticAnalyser& sema, StubClass* entry) {
    ClassDef* cls  = entry->def;
    bool      type_class = is_type_class(entry->name);
    bool      marker     = entry->name == "Protocol" || entry->name == "Any";

    // the declarations of the class are made by the first lookup of it, which can run while a
    // module of a program is being analysed: the nodes sema makes for the class (the types of its
    // methods, the types of its attributes) belong to the stub, not to the module of that program
    // (they are read by every analysis of the process, and the module of a program is freed with
    // its analysis). They are made under the module of the stub, like the ones of the declarations
    // parsed with it (load), so the ownership audit of a program does not see them.
    GCObject* previous_owner = GCObject::shared_owner();
    if (stub.stub_owner == nullptr) {
        stub.stub_owner = cast<Module>(stub.module);
    }
    GCObject::shared_owner() = stub.stub_owner;
    struct Restore {
        GCObject* owner;
        ~Restore() { GCObject::shared_owner() = owner; }
    } restore{previous_owner};

    // the regular classes are analysed like the classes of a program: the user classes inherit
    // their attributes. The errors of the analysis are dropped: a class of builtins.pyi derives
    // from a class that may not be analysed yet (`class Warning(Exception)`), and what its body
    // reports is not an error of the stub (the declarations of the methods and of the attributes
    // below are resolved quietly, for the same reason)
    if (!type_class && !entry->protocol && !marker) {
        std::size_t errors = sema.errors.size();
        sema.exec(cls, 0);
        sema.errors.resize(errors);
        strip_any(cls);
    }

    // the signatures of the methods, the type of the attributes
    Scope scope(sema.bindings);
    for (StringRef param: entry->type_params) {
        sema.bindings.add(param, nullptr, Type_t());
    }
    TypeParams none;
    for (StmtNode* stmt: cls->body) {
        if (FunctionDef* def = cast<FunctionDef>(stmt)) {
            entry->methods[str(def->name)].push_back(make_signature(sema, def, entry, entry->type_params));
            // the declaration of the method: a call reads the overloads of a constructor through
            // it (SemanticAnalyser::class_call). The key is in the table since the parse
            // (declare_class), only the value is written here
            Overloads* overloads = &entry->methods[str(def->name)];
            stub.method_defs[static_cast<FunctionDef const*>(def)] = overloads;
        } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
            Name* target = cast<Name>(ann->target);
            if (target != nullptr) {
                TypeExpr* type = sema.resolve_type_quiet(ann->annotation, 0);
                if (sema.is_type_quiet(type, 0, LOC)) {
                    entry->attributes[str(target->id)] = substitute(type, none, cls);
                }
            }
        }
    }

    // the classes analysed so far, by name: the errors of their declarations are reported by the
    // analyser of the stub while a program of the process is analysed, and collected with the
    // errors of the stub itself (stub_errors)
    stub.analysed_names[entry->name] = true;

    // published: from now on the declarations are read only, by every analysis of the process.
    // A release store: a thread that reads it true (an acquire load) also sees the declarations
    // made above, and the class is not analysed twice.
    entry->ready.store(true, std::memory_order_release);
    stub.analysed.fetch_add(1);
}

// the declaration table, filled when the stub is parsed: what a lookup needs to know about a
// class before its declarations are analysed (its name, its bases, whether it is a protocol)
static void declare_class(BuiltinStub& stub, SemanticAnalyser& sema, ClassDef* cls) {
    String name = str(cls->name);

    // the entries never move (a deque) and the stub frees them when it goes
    stub.storage.push_back(std::unique_ptr<StubClass>(new StubClass()));
    StubClass* entry = stub.storage.back().get();
    entry->name      = name;
    entry->def       = cls;
    for (TypeParam const& param: cls->type_params) {
        entry->type_params.push_back(param.name);
    }
    for (ExprNode* base: cls->bases) {
        if (Name* base_name = cast<Name>(base)) {
            entry->bases.push_back(str(base_name->id));
            entry->protocol = entry->protocol || str(base_name->id) == "Protocol";
        }
    }

    bool type_class = is_type_class(name);
    bool marker     = name == "Protocol" || name == "Any";

    if (entry->protocol && !is_protocol(name)) {
        stub.errors.push_back(fmtstr("protocol {} is not listed in builtin_stub.cpp", name));
    }

    // the protocols are types in the annotations of the stub, not visible to the programs
    if (entry->protocol || marker) {
        sema.bindings.add(cls->name, cls, Type_t());
    }

    // the regular classes are the classes of the programs: they are bound as names, their
    // declarations are analysed like the ones of a class of a program (analyse_class), by the
    // first lookup of them
    if (!type_class && !entry->protocol && !marker) {
        stub.class_defs[cls] = name;
        stub.exported.push_back(BindingEntry(cls->name, cls, Type_t()));
    }

    // the declaration of every method of the class: the overloads are filled when the class is
    // analysed, the key is here so a reader without the lock never sees the table grow
    for (StmtNode* stmt: cls->body) {
        if (FunctionDef* def = cast<FunctionDef>(stmt)) {
            stub.method_defs[static_cast<FunctionDef const*>(def)] = nullptr;
        }
    }

    stub.classes[name] = entry;
}

static void load(BuiltinStub& stub) {
    // what the declarations make belongs to them, not to a module being analysed
    GCObject* previous_owner     = GCObject::shared_owner();
    GCObject::shared_owner()     = nullptr;
    struct Restore {
        GCObject* owner;
        ~Restore() { GCObject::shared_owner() = owner; }
    } restore{previous_owner};

    String       source(builtin_stub_source);
    StringBuffer reader(source);
    Lexer        lex(reader);
    Parser       parser(lex);
    stub.module = parser.parse_module();

    for (ParsingError const& err: parser.get_errors()) {
        stub.errors.push_back(fmtstr("builtins.pyi: {}: {} (line {})", err.error_kind, err.message,
                                     err.received_token.line()));
    }

    // the analyser of the stub: it lives as long as the stub, so a class analysed by the first
    // lookup of it (ensure), later, is analysed by the same one that parsed the stub
    SemanticAnalyser& sema   = *stub.stub_sema;
    std::size_t       errors = sema.errors.size();
    // @overload: the decorator of the declarations
    sema.bindings.add(StringRef("overload"), nullptr, nullptr);

    Array<FunctionDef*> function_order;  // the first declaration of every function
    TypeParams          none;

    for (StmtNode* stmt: stub.module->body) {
        switch (stmt->kind) {
        // the class is declared here, its declarations are analysed by the first lookup of it
        // (ensure); object is the exception: every class of every program inherits its
        // attributes, so its table is complete before the first class of a program is analysed
        case NodeKind::ClassDef: {
            ClassDef* cls = cast<ClassDef>(stmt);
            declare_class(stub, sema, cls);
            if (str(cls->name) == "object") {
                stub.object = cls;
                stub.ensure("object");
            }
            break;
        }

        case NodeKind::FunctionDef: {
            FunctionDef* def  = cast<FunctionDef>(stmt);
            String       name = str(def->name);
            Overloads&   overloads = stub.functions[name];
            if (overloads.empty()) {
                function_order.push_back(def);
            } else if (!has_overload_decorator(def)) {
                stub.errors.push_back(fmtstr("builtins.pyi: {} is declared twice without @overload", name));
            }
            overloads.push_back(make_signature(sema, def, nullptr, Array<StringRef>()));
            stub.function_defs[def] = name;
            break;
        }
        case NodeKind::AnnAssign: {
            AnnAssign* ann    = cast<AnnAssign>(stmt);
            Name*      target = cast<Name>(ann->target);
            if (target == nullptr) {
                break;
            }
            TypeExpr* type = sema.resolve_type_quiet(ann->annotation, 0);
            if (sema.is_type_quiet(type, 0, LOC)) {
                stub.exported.push_back(BindingEntry(target->id, nullptr, substitute(type, none, ann)));
            }
            break;
        }
        case NodeKind::Expr: break;  // docstring
        default:
            stub.errors.push_back(fmtstr("builtins.pyi: unexpected statement {}", str(stmt->kind)));
        }
    }

    // the functions are values: their type is the arrow of their first declaration
    for (FunctionDef* def: function_order) {
        Signature const& first = stub.functions[str(def->name)][0];
        stub.exported.push_back(BindingEntry(def->name, def, signature_arrow(first, def, false)));
    }

    // the errors of the classes analysed here (object): the ones of the classes analysed by the
    // first lookup of them are collected with the others (stub_errors)
    for (std::size_t i = errors; i < sema.errors.size(); i++) {
        stub.errors.push_back(String("builtins.pyi: ") + String(sema.errors[i]->what()));
    }
    for (String const& message: stub.errors) {
        kwerror(outlog(), "{}", message);
    }

    // every analysis of the process uses the declarations (from any thread): the types made
    // from them belong to the module being analysed (GCObject::new_object)
    stub.module->share_recursively();
    // the class analysed above (object) is shared like the rest of the stub
    if (stub.object != nullptr) {
        stub.object->share_recursively();
    }

    // the module of the stub is the owner of the declarations of its classes: a class is analysed
    // by the first lookup of it (ensure), which can run while a module of a program is being
    // analysed, and the nodes sema makes for the class then belong to the stub, not to that module
    // (they are read by every analysis of the process, and the module of a program is freed with
    // its analysis)
    stub.stub_owner = cast<Module>(stub.module);
}

// the analyser of the stub, made once per process: the declarations of the classes are analysed
// by the first lookup of them (ensure), later, by the same one that parsed the stub
static SemanticAnalyser* stub_analyser() {
    static SemanticAnalyser* sema = new SemanticAnalyser(ImportLib::instance(), false);
    return sema;
}

BuiltinStub const& builtin_stub() {
    static BuiltinStub stub;
    static bool        loaded = [&]() {
        stub.stub_sema = stub_analyser();
        load(stub);
        return true;
    }();
    (void)loaded;
    return stub;
}

SemanticAnalyser* builtin_stub_sema() {
    // the stub is not loaded yet (no analysis of the process asked for it): there is nothing to
    // report from it
    return builtin_stub().stub_sema;
}

// the errors of the declarations of the classes analysed so far: the declarations of a class are
// made by the first lookup of it, so the analyser of the stub reports them while a program of the
// process is being analysed, and they are collected here (SEMA_Builtin_Stub). The errors of the
// classes analysed already are not reported twice: the errors of a class are dropped when it is
// analysed (make_signature, analyse_class), so what the analyser of the stub holds is what the
// class being analysed reported
Array<String> stub_errors() {
    BuiltinStub const& stub = builtin_stub();
    Array<String>      errors;
    std::lock_guard<std::recursive_mutex> lock(stub.mutex);
    for (auto& err: stub.stub_sema->errors) {
        errors.push_back(String("builtins.pyi: ") + String(err->what()));
    }
    return errors;
}

// used by the sema of attributes: the arrow of a bound method
Arrow* bound_method_arrow(Signature const& sig, TypeParams const& receiver, Node* parent) {
    Arrow*     arrow  = parent->new_object<Arrow>();
    TypeParams params = receiver;
    for (StringRef name: sig.type_params) {
        TypeExpr* bound = nullptr;
        if (!lookup_param(params, name, bound)) {
            params.push_back({name, nullptr});
        }
    }
    for (std::size_t i = sig.method ? 1 : 0; i < sig.params.size(); i++) {
        StubParam const& param = sig.params[i];
        if (in(param.kind, ArgumentKind::PosOnly, ArgumentKind::Regular)) {
            arrow->names.push_back(param.name);
            arrow->args.push_back(substitute(param.type, params, parent));
        }
    }
    arrow->returns = substitute(sig.returns, params, parent);
    return arrow;
}

}  // namespace lython
