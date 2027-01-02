#include "comptime/walk.h"
#include "sema/sema.h"
#include "builtin/operators.h"
#include "dependencies/fmt.h"
#include "parser/format_spec.h"
#include "utilities/guard.h"
#include "utilities/helpers.h"
#include "utilities/printing.h"
#include "utilities/strings.h"

#include "dependencies/formatter.h"

#define KW_SANITY_CHECK 1

namespace lython {

static String container_name(TypeExpr* type);
Arrow* get_arrow(
    SemanticAnalyser* self, ExprNode* fun, ExprNode* type, int depth, int& offset, ClassDef*& cls);



SemanticAnalyser::SemanticAnalyser(ImportLib* import, bool builtins): importsys(import) {
    if (builtins) {
        BuiltinStub const& stub = builtin_stub();
        for (BindingEntry const& entry: stub.exported) {
            bindings.add(entry.name, entry.value, entry.type);
        }
        builtin_object = stub.object;
    } else {
        stub_mode = true;
    }
}

bool SemanticAnalyser::add_name(StringRef name, ExprNode* value, ExprNode* type) {
    bindings.add(name, value, type);
    return true;
}

void SemanticAnalyser::mark_unresolved(Name_t* n) {
    // the names of builtins.pyi are shared by every analysis (and thread): not written
    if (n == nullptr || n->shared) {
        return;
    }
    if (unresolved_names.find(n) == unresolved_names.end()) {
        unresolved_marks.push_back(n);
    }
    unresolved_names[n] = true;
}

// the type of a name sema could not resolve: the uses of the value are not reported again
bool SemanticAnalyser::is_unresolved_type(ExprNode* type) {
    return type != nullptr && !unresolved_names.empty() && unresolved_type(type, 0);
}

// the same, walking the members of a union and the parameters of a subscript (shallow)
bool SemanticAnalyser::unresolved_type(ExprNode* type, int depth) {
    if (type == nullptr || unresolved_names.empty() || depth > 4) {
        return false;
    }
    switch (type->kind) {
    case NodeKind::Name: {
        Name* name = cast<Name>(type);
        return name != nullptr && !name->shared && unresolved_names.find(name) != unresolved_names.end();
    }
    case NodeKind::Subscript: {
        // list[undefined_name] is still a list (the parameter is unknown, the container is not):
        // only the value of the subscript can be an unresolved name
        Subscript* sub = cast<Subscript>(type);
        return sub != nullptr && unresolved_type(sub->value, depth + 1);
    }
    case NodeKind::BinOp: {
        // undefined_name | int: a union of an unknown type is unknown
        BinOp* op = cast<BinOp>(type);
        return op != nullptr && op->op == BinaryOperator::BitOr &&
               (unresolved_type(op->left, depth + 1) || unresolved_type(op->right, depth + 1));
    }
    default: return false;
    }
}

BindingEntry* SemanticAnalyser::declared_binding(StringRef name) {
    if (scope_declarations.empty() || function_scopes.empty()) {
        return nullptr;
    }
    ScopeDeclarations const& decl = scope_declarations[scope_declarations.size() - 1];

    // global: the module level binding (before the first function scope)
    // nonlocal: the binding of an enclosing function
    int start = 0;
    int end   = 0;
    if (contains(decl.globals, name)) {
        end = function_scopes[0];
    } else if (contains(decl.nonlocals, name)) {
        start = function_scopes[0];
        end   = nonlocal_end();
    } else {
        return nullptr;
    }

    for (int i = end - 1; i >= start; i--) {
        if (bindings.bindings[i].name == name) {
            return &bindings.bindings[i];
        }
    }
    return nullptr;
}

bool SemanticAnalyser::add_name(ExprNode* expr, ExprNode* value, ExprNode* type) {
    auto* name = cast<Name>(expr);
    // the binding comes from an `x: T` annotation: the name is redeclared, not just assigned
    bool annotated = binding_annotated;
    // the node the report of the rule points at as the target of this binding (`x` of
    // `x: i32 = 1`): the binding entry of a name holds the *value* of its statement, the target
    // of it is the declaration of the name and nothing else
    Node* target = binding_target(expr);

    if (name != nullptr && !scope_declarations.empty()) {
        scope_declarations[scope_declarations.size() - 1].assigned.push_back(name->id);
    }

    // global x; x = value: the module variable is assigned, its type must match
    if (name != nullptr) {
        // a comprehension variable has its own scope (python 3): the `global x` of the enclosing
        // function does not reach it, `[x for x in ...]` binds a name of the comprehension
        if (comprehension_targets == 0) {
            if (BindingEntry* entry = declared_binding(name->id)) {
                name->ctx = ExprContext::Store;
                // the declaration of the name (`global x`): the related location of the report of
                // the rule when the name is bound again with another type
                mark_first_declaration(name->id, name);
                if (entry->type == nullptr) {
                    entry->type = type;
                } else if (type != nullptr) {
                    typecheck(name, entry->type, value, type, LOC);
                }
                name->type = entry->type;
                return true;
            }
        }
    }

    if (name != nullptr) {
        // one name, one type: the declaration of a name (`global x`, `nonlocal x`) is not a
        // binding of its own, the type of the name is the one of its first binding in the scope
        // it is declared for. The declaration is the related location of the report of the rule
        // when the name is bound again with another type, it does not retype the name. The mark
        // is kept only while the binding of it is analysed: the name is a declaration of the
        // scope that declared it, not of the scopes it is looked up in
        DeclaredName declared{this, name->id};
        // the binding of the name in its scope before this one (nullptr the first time)
        BindingEntry const* previous = scope_binding(name->id);
        // the related location of the report of the rule: the target of the first binding of
        // the name in its scope, kept by every later binding of it (see BindingEntry::declaration)
        Node* declaration = previous != nullptr ? previous->declaration : target;
        // the target of the statement that binds the name (`x` of `x = 1`) is the declaration of
        // it: the binding entry of a name holds the *value* of its statement, so the report of
        // the rule cannot find the declaration of the name in it afterwards. The first binding
        // of the name in its scope keeps its target as the declaration the report points at
        if (previous == nullptr && target != nullptr) {
            mark_first_declaration(name->id, target);
        }
        // one name, one type: the first binding of the name in its scope fixes its type, a
        // later binding of another type is an error (`Any` opts out, see check_one_type). The
        // name keeps the type of its first binding (the report is the only diagnostic of the
        // name, the uses of it are not reported again)
        if (previous != nullptr) {
            // the declaration of a name is not a binding of its own: the type of the name is the
            // one of its first binding in the scope it is declared for, the declaration is not a
            // retype of it. The name keeps the type of that binding (`global x` of a function
            // that binds `x` with a value of another type is a retype of the name, reported
            // where the binding is)
            if (declared_name(name->id) && scope_open(name->id)) {
                type = previous->type;
            }
            // the previous binding is not a binding sema knows the type of (an unannotated
            // parameter, the target of a `for`, ...): it did not fix the type of the name, this
            // binding is its first one sema knows and it is not a retype of it
            bool open = contains(open_names, name->id) ||
                        (previous->type == nullptr && !type_known_name(name->id)) ||
                        binding_for_target || open_type(name->id, previous->value);
            if (open) {
                // the binding does not carry a type sema knows (an unannotated parameter, the
                // target of a `for`): the name stays open, every binding of it is accepted until
                // one carries a type sema knows. A binding that does carry one (`a = 1` after
                // `def f(a):`) fixes the type of the name: the next binding is checked against it
                if (type == nullptr) {
                    mark_open_type(name->id, expr);
                    mark_scope_open(name->id);
                }
                declaration = target;
                // the binding that did not fix the type of the name (the parameter of the
                // signature) is no more the one the mark of the first declaration points at:
                // the first binding of the body is its first one sema knows
                if (open_binding(name->id)) {
                    drop_first_declarations(name->id);
                }
                // the first binding of the body is the first one sema knows of the name: it is
                // the declaration the report points at from now on
                if (target != nullptr) {
                    mark_first_declaration(name->id, target);
                }
            } else if (scope_open(name->id)) {
                // the previous binding of the name did not fix its type (an unannotated
                // parameter, the target of a `for`) or the rule was already reported for it in
                // this scope: this binding is not a retype of the name, the name keeps the type
                // of its first binding sema knows
                type = previous->type;
            } else {
                // the report is about the binding that carries an annotation of its own: a plain
                // assignment does not redeclare the name, it is checked against its type
                check_one_type(expr, value, type, annotated);
            }
            // the name keeps the type of its first binding: the report of the rule is the only
            // diagnostic of the name, its later uses are not reported again (a class of the
            // program is such a type: `p = P(3)` then `p = "s"` reports the retype and the
            // program keeps working with the `p` of its first binding)
            if (type != nullptr && previous->type != nullptr &&
                !compatible(previous->type, type) &&
                // an instance of a class of the program is a type sema knows only through the
                // statements of its own body (`p = P(3)` then `p = Pos(-5)`): the rule does not
                // report it (see report_retype), so the name is bound with the value of the
                // binding and the uses of it are checked against that value
                !(is_class_type(previous->type) && is_class_type(type))) {
                // the name keeps the type of its first binding: the report of the rule is the
                // only diagnostic of it, the uses of the name are not reported again
                type = previous->type;
            }
        }

        name->ctx      = ExprContext::Store;
        name->type     = type;
        // the binding entry keeps the node of the first declaration of the name, not the value
        // it binds: the related location of the report of the rule is the name of the declaration
        // (`x` of `x: i32 = 1`), never its value (`1` of it)
        add_name(name->id, value, type);
        bindings.bindings[bindings.bindings.size() - 1].annotated   = annotated;
        bindings.bindings[bindings.bindings.size() - 1].declaration = declaration;
        return true;
    }

    return false;
}

// the annotation `x: Any`: the name holds values of several types and opts out of the "one
// name, one type" rule. `Any` is a marker of builtins.pyi (it is not bound as a name of a
// program), so the annotation is its own node: the `Name` `Any`, `typing.Any` or
// `typing_extensions.Any`, or a union holding one of them
bool SemanticAnalyser::annotation_is_any(ExprNode* annotation) {
    if (annotation == nullptr) {
        return false;
    }
    if (Name* name = cast<Name>(annotation)) {
        return str(name->id) == "Any";
    }
    if (Attribute* attr = cast<Attribute>(annotation)) {
        return str(attr->attr) == "Any";
    }
    // a subscript of the marker (`Any[int]`): the container of it is the marker
    if (Subscript* sub = cast<Subscript>(annotation)) {
        return annotation_is_any(sub->value);
    }
    if (BinOp* op = cast<BinOp>(annotation)) {
        if (op->op == BinaryOperator::BitOr) {
            return annotation_is_any(op->left) || annotation_is_any(op->right);
        }
    }
    return false;
}

// `Any` is a marker of builtins.pyi: it is not bound as a name of a program, so the annotation
// `x: Any` is the `Name` node itself (an unknown type, `Any`), not the class of the stub
bool SemanticAnalyser::type_is_any(TypeExpr* type) {
    if (type == nullptr) {
        return false;
    }
    if (Name* name = cast<Name>(type)) {
        return str(name->id) == "Any";
    }
    if (Attribute* attr = cast<Attribute>(type)) {
        return str(attr->attr) == "Any";
    }
    // a subscript of the marker (`Any[int]`)
    if (Subscript* sub = cast<Subscript>(type)) {
        return type_is_any(sub->value);
    }
    // a union holding Any: every member may be it
    if (is_union(type)) {
        Array<TypeExpr*> members;
        union_members(type, members);
        for (TypeExpr* member: members) {
            if (type_is_any(member)) {
                return true;
            }
        }
    }
    return false;
}

void SemanticAnalyser::check_one_type(ExprNode*     target,
                                     ExprNode*     value,
                                     TypeExpr*     type,
                                     bool          annotated,
                                     int           depth) {
    Name* name = cast<Name>(target);
    if (name == nullptr) {
        return;
    }
    // the names of a class body are the attributes of the class, the other scopes bind them
    if (block_kind() == CodeBlock::Class) {
        if (ClassDef* cls = cast<ClassDef>(current_block()->node)) {
            check_one_attribute_type(cls, name->id, value, type, annotated, target);
        }
        return;
    }
    if (BindingEntry const* previous = scope_binding(name->id)) {
        // the statement that bound the name the first time is the related location of the report
        report_retype(target, value, name->id, previous->type, declaration_of(name->id, previous),
                      previous->annotated, type, annotated, depth);
    }
}

// The target of the statement that binds a name: the related location of the report of the
// "one name, one type" rule is the name of the declaration (`x` of `x: i32 = 1`), never the
// value it binds (`1` of it). The statement of a binding is a `Name`, an `Attribute`
// (`self.x`), a `TupleExpr` (`x, y = ...`) or the name of a `for` target; anything else (a
// subscript, a call, ...) has no name of its own and is the fallback
Node* SemanticAnalyser::binding_target(Node* binding) {
    if (binding == nullptr) {
        return nullptr;
    }
    switch (binding->kind) {
    case NodeKind::Name:
    case NodeKind::Attribute:
        return binding;
    case NodeKind::TupleExpr: {
        TupleExpr* tup = cast<TupleExpr>(binding);
        if (tup != nullptr && !tup->elts.empty()) {
            return binding_target(tup->elts[0]);
        }
        return binding;
    }
    default:
        return nullptr;
    }
}

// The node the report of the "one name, one type" rule points at as the first declaration of
// `name`: the target of the statement that bound it the first time (`x` of `x: i32 = 1`,
// `self.x` of `self.x = 1`), the statement itself when it has no name of its own, and `nullptr`
// when the first binding is not known here. The binding entry of a name holds the *value* of
// the statement that bound it, so the target of that value is looked up in the marks of
// mark_first_declaration (the target of the binding of a name is marked there too)
Node* SemanticAnalyser::first_binding(StringRef name, Node* binding) {
    // the target of the binding wins over the binding itself: the binding entry of a name holds
    // the *value* of its statement, and the value is marked as a declaration too (the statements
    // that have no target of their own), but the report points at the name of the declaration
    Node* target = binding_target(binding);
    if (target != nullptr && first_declaration(name, target) != nullptr) {
        return target;
    }
    // the binding itself: the statements that have no target of their own (the value of a `for`,
    // the name of a `global`) are marked as declarations of the name
    if (first_declaration(name, binding) != nullptr) {
        return binding;
    }
    // the fallback is the binding itself, never the target of it: the target of a binding is
    // the declaration the report points at only when that binding gave the name its type, a
    // later binding of the name is not the declaration of the name
    return binding;
}

// The node the report of the "one name, one type" rule points at as the first declaration of
// `name`: the target of the statement that bound the name the first time in its scope (`x` of
// `x: i32 = 1`), recorded in the binding entry by add_name and carried by every later binding
// of the name. After a binding that did not fix the type of the name (an unannotated parameter,
// the target of a `for` sema cannot type) it is the target of the first binding that did
// (`def f(a):` then `a = 1` then `a = "s"`: the `a` of `a = 1`)
Node* SemanticAnalyser::declaration_of(StringRef /*name*/, BindingEntry const* previous) const {
    if (previous == nullptr) {
        return nullptr;
    }
    if (previous->declaration != nullptr) {
        return previous->declaration;
    }
    // a binding add_name did not make (a parameter of the signature): its value, if any
    return previous->value;
}

// The attributes of a class body: the name is not bound in the bindings of the class, it is
// the attribute of the class the statement binds
void SemanticAnalyser::check_one_attribute_type(ClassDef* cls, StringRef name, ExprNode* value,
                                                TypeExpr* type, bool annotated,
                                                ExprNode* target) {
    int id = cls != nullptr ? cls->get_attribute(name) : -1;
    if (id >= 0 && !cls->attributes[id].inherited) {
        // the statement that gave the attribute its type is the related location of the report
        // (see mark_first_declaration); the target of the binding is the fallback
        Node* first = first_binding(name, cls->attributes[id].stmt);
        if (first == nullptr) {
            first = binding_target(cls->attributes[id].stmt);
        }
        report_retype(target, value, name, cls->attributes[id].type, first,
                      cls->attributes[id].annotated, type, annotated);
    }
}

// The attributes a method binds on `self` (`self.x = ...`): the class keeps them, the method
// scope does not (its bindings are dropped on return), so the types of the attributes of the
// class seen so far are remembered here. `self.x` of one method is not the same name as the
// `x` of the class body: the two are checked apart, a subclass method sees the attributes of
// its own class only (the inherited ones are skipped).
void SemanticAnalyser::check_method_attribute(ClassDef* cls, StringRef name, ExprNode* value,
                                              TypeExpr* type, bool annotated, ExprNode* target) {
    if (cls == nullptr) {
        return;
    }
    // the method binds a local name of its own (`self`, the parameters): it is not the
    // attribute of the class
    if (scope_binding(name) != nullptr) {
        return;
    }
    auto& seen = ctor_attributes[cls->name];
    auto  it   = seen.find(name);
    if (it != seen.end()) {
        // the statement that gave the attribute its type is the related location of the report;
        // the target of that statement (`self.x`) is the fallback
        Node* first = first_binding(name, it->second.stmt);
        if (first == nullptr) {
            first = binding_target(it->second.stmt);
        }
        report_retype(target, value, name, it->second.type, first, it->second.annotated, type,
                      annotated);
        return;
    }
    // the attribute of the class itself (`self.x` of a method, `x` of the class body)
    int id = cls->get_attribute(name);
    if (id >= 0 && !cls->attributes[id].inherited) {
        // an attribute declared `Any` opts out of the rule: the first binding of it in a method
        // does not report against the `Any` of the class body
        if (type_is_any(cls->attributes[id].type)) {
            return;
        }
        Node* first = first_binding(name, cls->attributes[id].stmt);
        if (first == nullptr) {
            first = binding_target(cls->attributes[id].stmt);
        }
        report_retype(target, value, name, cls->attributes[id].type, first,
                      cls->attributes[id].annotated, type, annotated);
    }
    // a binding whose type sema could not compute does not fix the type of the attribute: the
    // next binding of it is the first one sema knows
    if (type == nullptr) {
        return;
    }
    AttributeType seen_type{type, target, annotated};
    seen[name] = seen_type;
}

// `type` binds `name` again in its scope: the report of the rule, unless the name opts out
// (`Any`) or the type does not match the rule at all (see the checks below)
void SemanticAnalyser::report_retype(ExprNode*     target,
                                     ExprNode*     value,
                                     StringRef     name,
                                     TypeExpr*     old_t,
                                     Node*         first,
                                     bool          was_annotated,
                                     TypeExpr*&    new_t,
                                     bool          annotated,
                                     int           depth) {
    if (old_t == nullptr || new_t == nullptr) {
        return;
    }
    // `Any` on either side opts out: the name holds values of several types
    if (type_is_any(old_t) || type_is_any(new_t)) {
        return;
    }
    // `x: int = 1` then `x: str = "s"`: a second annotation of another type redeclares the
    // name. A plain assignment (`x = "s"`) does not redeclare it: it is a value of another type
    // assigned to the name, whatever the annotation of the name is
    bool redeclared = annotated;
    // the same type (`x: i32 = 0` of a class body then `self.x = 2` of a method, `x: int = 0`
    // then `x = 2`): not a retype of the name, a plain assignment of it is never reported
    if (equal(old_t, new_t) || compatible(old_t, new_t, depth)) {
        return;
    }
    // the type parameters of a generic class are unknown types: `d: dict[str, T]` then
    // `d[k] = [...]` binds T to the value, it is not another type of the name
    if (holds_type_param(old_t) || holds_type_param(new_t)) {
        return;
    }
    // the same for the types sema cannot know the content of (`dict_keys[T]`, `Iterator[]`,
    // the object types of builtins.pyi): they are not types the name was declared with
    if (unknown_type(old_t) || unknown_type(new_t)) {
        return;
    }
    // two instances of classes of the program: sema does not know the whole of them (the
    // attributes can be stored anywhere) and a subclass relation is not always visible, so the
    // retype is not reported (`p = P(3)` then `p = Pos(-5)`). A class and a type sema does know
    // (`p = P()` then `p = 1`) is a retype of the name and is reported
    if (is_class_type(old_t) && is_class_type(new_t)) {
        return;
    }
    // an accumulator loop (`seed = 0` then `seed = <the value it counts>`) keeps its first type
    // and reports it once, at the binding that does not match it: one report per name of the
    // scope now analysed (the names of two functions are two names)
    if (name_reported(name)) {
        return;
    }
    mark_reported(name);
    // the name is reported: a later binding of it in the same scope is not reported again
    mark_scope_open(name);
    // the report is made once per name of the scope, the binding it is made for is the last one
    // sema sees of the name: the type of the name is the one of the binding the rule was
    // reported on, the value sema binds for the uses of the name is that type
    TypeExpr* reported = new_t;
    new_t              = old_t;
    // the statement that binds the name the second time (the report is anchored on it); the
    // first declaration of the name is the related location of the record
    SEMA_ERROR(target, RedeclaredName, name, old_t, reported, first, redeclared);
}

// The report of the rule is made once per name of the scope now analysed: the names of two
// functions are two names, so the list of the reported names belongs to the scope
bool SemanticAnalyser::name_reported(StringRef name) const {
    return !scope_reported.empty() && contains(scope_reported[scope_reported.size() - 1], name);
}

void SemanticAnalyser::mark_reported(StringRef name) {
    if (!scope_reported.empty()) {
        scope_reported[scope_reported.size() - 1].push_back(name);
    }
}

// a name the "one name, one type" rule did not hold for in the scope now analysed (an
// unannotated parameter, the target of a `for`): see scope_open_names
bool SemanticAnalyser::scope_open(StringRef name) const {
    return !scope_open_names.empty() && contains(scope_open_names[scope_open_names.size() - 1], name);
}

void SemanticAnalyser::mark_scope_open(StringRef name) {
    if (!scope_open_names.empty()) {
        scope_open_names[scope_open_names.size() - 1].push_back(name);
    }
}

// The binding of `name` in the current function or module scope (nullptr in class bodies,
// for comprehension variables or when the name is not bound in this scope yet)
BindingEntry const* SemanticAnalyser::scope_binding(StringRef name) {
    if (comprehension_targets > 0) {
        return nullptr;
    }
    StmtNode* ns = current_namespace();
    if (ns != nullptr && ns->kind == NodeKind::ClassDef) {
        return nullptr;
    }
    int start = function_scopes.empty() ? module_start : function_scopes[function_scopes.size() - 1];
    for (int i = int(bindings.bindings.size()) - 1; i >= start && i >= 0; i--) {
        if (bindings.bindings[i].name == name) {
            return &bindings.bindings[i];
        }
    }
    return nullptr;
}

Name* SemanticAnalyser::make_ref(Node* parent, StringRef const& name, ExprNode* type) {
    return bindings.make_reference(parent, name, type);
}
Name* SemanticAnalyser::make_ref(Node* parent, String const& name, ExprNode* type) {
    return make_ref(parent, StringRef(name), type);
}

// The types sema takes from the AST of a module it does not own
// -------------------------------------------------------------
//
// A module the analysis does not own is a module it reads: the declarations of builtins.pyi (a
// shared tree, read by every analysis of the process), the module of an import (the cache frees
// it with the analysis that read it, a module a caller published through ImportLib::add_module is
// freed by its builder). A type sema returns from such a tree - the arrow of one of its functions,
// the type of one of its attributes, the return type of one of its methods - would be a pointer
// into that AST: the type of the analysis would dangle when the module is dropped. Every type
// sema takes out of a tree it does not own is therefore *copied* here, as a node of the tree of
// the module it analyses (GCObject::new_object parents it to GCObject::shared_owner).
//
// The copy is structural: the nodes of the type are made again under `own` and their references
// are copied, so `equal()` (structural) still holds between a type of the analysis and the type of
// the module read. The locations are those of the source, the type prints as written.
namespace {

// the copy is made under the module of the analysis: GCObject::new_object parents it to
// GCObject::shared_owner, so it belongs to this analysis, not to the tree it was read of. The
// kind of a node is set by its constructor, so the node is made through GCObject::new_root and
// parented with GCObject::add_child (the kind of the type it copies)
// (a function, not a GNU statement expression: MSVC has none)
template <typename KIND, typename Parent>
static KIND* copy_type_node(Parent* parent) {
    KIND* node = GCObject::new_root<KIND>();
    parent->add_child(node);
    return node;
}
#define LY_COPY_TYPE(KIND) copy_type_node<KIND>(parent)

// the location of the type is the one of the source: the copy prints as written
static void copy_location(TypeExpr* dst, TypeExpr const* src) {
    dst->lineno         = src->lineno;
    dst->col_offset     = src->col_offset;
    dst->end_lineno     = src->end_lineno;
    dst->end_col_offset = src->end_col_offset;
}

// the copy of `type` under `parent`: every node of the type is made again under `parent` and its
// references are copied too (a reference left as it is would point into the tree the type was
// read of), `made` holds the copies so that a type that refers to itself is copied once
static TypeExpr* copy_type(TypeExpr* type, Node* parent,
                           std::unordered_map<ExprNode*, ExprNode*>& made, int depth) {
    if (type == nullptr || depth > 32) {
        return type;
    }
    if (std::unordered_map<ExprNode*, ExprNode*>::const_iterator found = made.find(type);
        found != made.end()) {
        return found->second;
    }

    // the reference of a node that holds a type: copied of this analysis too. A node that is not
    // a type sema knows (a Constant, an expression) is not copied: it is a node of the tree the
    // type was read of, and copying it would leave the analysis with a node it does not own
    auto member = [&](ExprNode* value) -> ExprNode* {
        if (value == nullptr) {
            return nullptr;
        }
        switch (value->kind) {
        case NodeKind::Name:
        case NodeKind::Subscript:
        case NodeKind::Arrow:
        case NodeKind::DictType:
        case NodeKind::SetType:
        case NodeKind::ArrayType:
        case NodeKind::TupleType:
        case NodeKind::BinOp:
        case NodeKind::BuiltinType:
        case NodeKind::TypeVarType:
            return copy_type(value, parent, made, depth + 1);
        default:
            return value;
        }
    };

    TypeExpr* result = nullptr;
    switch (type->kind) {
    case NodeKind::Name: {
        Name const* name = static_cast<Name const*>(type);
        Name*       clone = LY_COPY_TYPE(Name);
        clone->id         = name->id;  // a StringRef is the id of the string database
        clone->ctx        = name->ctx;
        clone->type       = member(name->type);
        result           = clone;
        break;
    }
    case NodeKind::Subscript: {
        Subscript const* sub = static_cast<Subscript const*>(type);
        Subscript*       clone = LY_COPY_TYPE(Subscript);
        clone->value = member(sub->value);
        clone->slice = member(sub->slice);
        clone->ctx   = sub->ctx;
        result      = clone;
        break;
    }
    case NodeKind::Arrow: {
        Arrow const* arrow = static_cast<Arrow const*>(type);
        Arrow*       clone  = LY_COPY_TYPE(Arrow);
        for (ExprNode* arg: arrow->args) {
            clone->args.push_back(member(arg));
        }
        // the names of the parameters, their defaults and their keyword only flag are read by a
        // call (Arrow::names, Arrow::defaults, Arrow::kwonly): the copy has them, it does not
        // read them from the arrow of the module it was copied of
        for (int i = 0; i < int(arrow->names.size()); i++) {
            clone->names.push_back(arrow->names[i]);
        }
        for (auto const& entry: arrow->defaults) {
            clone->defaults[entry.first] = entry.second;
        }
        for (int i = 0; i < int(arrow->kwonly.size()); i++) {
            clone->kwonly.push_back(arrow->kwonly[i]);
        }
        clone->variadic = arrow->variadic;
        clone->returns  = member(arrow->returns);
        result         = clone;
        break;
    }
    case NodeKind::DictType: {
        DictType const* dict = static_cast<DictType const*>(type);
        DictType*       clone = LY_COPY_TYPE(DictType);
        clone->key   = member(dict->key);
        clone->value = member(dict->value);
        result      = clone;
        break;
    }
    case NodeKind::SetType: {
        SetType const* set = static_cast<SetType const*>(type);
        SetType*       clone = LY_COPY_TYPE(SetType);
        clone->value = member(set->value);
        result      = clone;
        break;
    }
    case NodeKind::ArrayType: {
        ArrayType const* array = static_cast<ArrayType const*>(type);
        ArrayType*       clone  = LY_COPY_TYPE(ArrayType);
        clone->value = member(array->value);
        result      = clone;
        break;
    }
    case NodeKind::TupleType: {
        TupleType const* tuple = static_cast<TupleType const*>(type);
        TupleType*       clone  = LY_COPY_TYPE(TupleType);
        for (ExprNode* elt: tuple->types) {
            clone->types.push_back(member(elt));
        }
        clone->variadic = tuple->variadic;
        result         = clone;
        break;
    }
    case NodeKind::BinOp: {
        // `int | None`: a union of types, its members are copied and the union is made again
        if (is_union(type)) {
            Array<TypeExpr*> members;
            union_members(type, members);
            Array<TypeExpr*> copied;
            for (TypeExpr* elt: members) {
                copied.push_back(member(elt));
            }
            result = make_union(copied, parent);
            break;
        }
        // an expression of the AST that is not a type sema knows: the reference is kept
        result = type;
        break;
    }
    case NodeKind::BuiltinType: {
        // a builtin type sema made for an analysis (make_ref): its name is the type
        BuiltinType const* builtin = static_cast<BuiltinType const*>(type);
        BuiltinType*       clone = LY_COPY_TYPE(BuiltinType);
        clone->name          = builtin->name;
        clone->native_macro  = builtin->native_macro;
        result              = clone;
        break;
    }
    case NodeKind::TypeVarType: {
        // a type variable of the module read: the copy keeps the name, not the definition (a
        // node of that module, it dangles once the module is freed)
        TypeVarType* clone = LY_COPY_TYPE(TypeVarType);
        clone->name        = static_cast<TypeVarType const*>(type)->name;
        result             = clone;
        break;
    }
    default:
        // a node sema does not use as a type (a call, a constant, a class): the reference is kept
        result = type;
        break;
    }

    // the copy belongs to this analysis whatever the kind of the node it copies: a node sema does
    // not know as a type is not copied (the reference would point into the tree the type was read
    // of), but a node it does know is adopted as a node of the tree of the analysis, so that no
    // type of the analysis points into the AST of a module that can be freed
    if (result != nullptr && result != type && result->get_gc_parent() == nullptr) {
        parent->add_child(result);
    }

    if (result == nullptr || result == type) {
        return result;
    }
    copy_location(result, type);
    made[type] = result;
    return result;
}

}  // namespace

// the type sema takes from the AST of a module it does not own: a copy of it, made under the
// module of this analysis (see the comment above). The static types of builtins.pyi have no owner
// and no children (src/sema/builtin.cpp), a type of this analysis is its own
TypeExpr* SemanticAnalyser::own_type(TypeExpr* type) {
    if (type == nullptr || own == nullptr || type->get_gc_parent() == nullptr ||
        GCObject::owned_by(type, own)) {
        return type;
    }
    std::unordered_map<ExprNode*, ExprNode*> made;
    return copy_type(type, own, made, 0);
}

// the type of a name an import binds: the binding of this analysis must not point into the AST of
// the module read (the cache frees its modules, the AST of a module a caller published is freed by
// its builder): the type is copied of this analysis (own_type)
TypeExpr* SemanticAnalyser::read_type(TypeExpr* type) {
    return own_type(type);
}

// the type sema returns from the AST of a module it does not own: the arrow of one of its
// functions, the type of one of its attributes, the return type of one of its methods. It is
// copied of this analysis (own_type) so that no type of the analysis points into that AST
TypeExpr* SemanticAnalyser::read_result(TypeExpr* type) {
    return own_type(type);
}

bool SemanticAnalyser::typecheck(
    ExprNode* lhs, TypeExpr* lhs_t, ExprNode* rhs, TypeExpr* rhs_t, CodeLocation const& loc) {

    if (lhs_t != nullptr && rhs_t != nullptr && semalog.is_enabled(LogLevel::Debug)) {
        semalog.debug(loc,
                      "lhs_t: `{}` kind `{}` rhs_t: `{}` kind:{}",
                      str(lhs_t),
                      int(lhs_t->kind),
                      str(rhs_t),
                      int(rhs_t->kind));
    }

    auto match = compatible(lhs_t, rhs_t);

    // `Any` on either side: the name holds values of several types, the value is not checked
    // against it (`x: Any = 1`, `x = "s"` of a name declared `Any`)
    if (type_is_any(lhs_t) || type_is_any(rhs_t)) {
        return true;
    }

    if (!match) {
        SEMA_ERROR(lhs, TypeError, lhs, lhs_t, rhs, rhs_t, loc);
    }
    return match;
}

// Python generic aliases that map to the lython container types
enum class GenericKind
{
    None,
    Array,
    Dict,
    Set,
    Tuple,
    Callable,
};

static GenericKind generic_kind(Bindings& bindings, ExprNode* expr) {
    Name* name = cast<Name>(expr);
    if (name == nullptr) {
        return GenericKind::None;
    }

    // user definitions shadow the aliases
    if (bindings.find(name->id) != nullptr) {
        return GenericKind::None;
    }

    String id = str(name->id);
    if (id == "list" || id == "List" || id == "Array") {
        return GenericKind::Array;
    }
    if (id == "dict" || id == "Dict") {
        return GenericKind::Dict;
    }
    if (id == "set" || id == "Set" || id == "frozenset") {
        return GenericKind::Set;
    }
    if (id == "tuple" || id == "Tuple") {
        return GenericKind::Tuple;
    }
    if (id == "Callable") {
        return GenericKind::Callable;
    }
    return GenericKind::None;
}

// the type parameters of the class or the function a type was written in: the generics are
// erased, a parameter is an unknown type, not a type of a value (`d: dict[str, T]` then
// `d[k] = [...]` binds T, it does not retype `d`). The parameters are the names bound with a
// `type_param` binding in the current scope (the ones of the enclosing def / class).
bool SemanticAnalyser::holds_type_param(TypeExpr* type) {
    if (type == nullptr) {
        return false;
    }
    auto is_param = [&](ExprNode* node) {
        Name* name = cast<Name>(node);
        return name != nullptr && bindings.find(name->id) != nullptr &&
               bindings.find(name->id)->type_param;
    };
    switch (type->kind) {
    case NodeKind::Name: return is_param(type);
    case NodeKind::Subscript: {
        Subscript* sub = cast<Subscript>(type);
        return is_param(sub->value) || holds_type_param(sub->slice);
    }
    case NodeKind::ArrayType: return holds_type_param(cast<ArrayType>(type)->value);
    case NodeKind::SetType: return holds_type_param(cast<SetType>(type)->value);
    case NodeKind::DictType: {
        DictType* dict = cast<DictType>(type);
        return holds_type_param(dict->key) || holds_type_param(dict->value);
    }
    case NodeKind::TupleType: {
        TupleType* tuple = cast<TupleType>(type);
        for (TypeExpr* elt: tuple->types) {
            if (holds_type_param(elt)) {
                return true;
            }
        }
        return false;
    }
    default: return false;
    }
}

// a type sema does not know the content of: an object type of builtins.pyi whose parameter is
// unknown (`Iterator[]`, `dict_keys[T]`, `generator[]`), a subscript of a generic alias whose
// parameters were not resolved, a container of an unknown element
bool SemanticAnalyser::unknown_type(TypeExpr* type) {
    if (type == nullptr) {
        return false;
    }
    if (Subscript* sub = cast<Subscript>(type)) {
        Name* name = cast<Name>(sub->value);
        if (name != nullptr && !protocol_name(name).empty() &&
            (is_protocol_type(str(name->id)) || is_object_type(str(name->id)))) {
            // the type sema does not know the content of (an `async def` without a return
            // annotation gives `coroutine[None]`, a coroutine of an unknown value)
            return sub->slice == nullptr || unknown_type(sub->slice);
        }
        return generic_kind(bindings, sub->value) != GenericKind::None;
    }
    if (ArrayType* array = cast<ArrayType>(type)) {
        return array->value == nullptr;
    }
    if (SetType* set = cast<SetType>(type)) {
        return set->value == nullptr;
    }
    if (DictType* dict = cast<DictType>(type)) {
        return dict->key == nullptr || dict->value == nullptr;
    }
    if (TupleType* tuple = cast<TupleType>(type)) {
        for (TypeExpr* elt: tuple->types) {
            if (unknown_type(elt)) {
                return true;
            }
        }
        return false;
    }
    return false;
}

// an instance of a class of the program: sema does not know its whole content (an attribute can
// be stored anywhere), its names are not types the "one name, one type" rule can hold to
bool SemanticAnalyser::is_class_type(TypeExpr* type) {
    return type != nullptr && find_class(type) != nullptr;
}

TypeExpr* SemanticAnalyser::resolve_type(ExprNode* annotation, int depth) {
    if (annotation == nullptr) {
        return nullptr;
    }

    if (ignore_annotations) {
        return nullptr;
    }
    // "Point": a forward reference (python keeps the string), not resolved: an unknown type
    if (Constant* cst = cast<Constant>(annotation)) {
        if (cst->value.is_type<String>()) {
            return nullptr;
        }
    }

    // from __future__ import annotations: python never evaluates them, an annotation sema
    // cannot use (an undefined name, a value) is an unknown type, not an error; the same for
    // the annotations of the local variables (python never evaluates them either)
    if ((lazy_annotations || unevaluated_annotation) && !resolving_lazy) {
        std::size_t before = errors.size();
        resolving_lazy     = true;
        TypeExpr* type     = resolve_type(annotation, depth);
        if (type != nullptr && !is_type(type, depth, LOC, false)) {
            type = nullptr;
        }
        resolving_lazy = false;
        if (errors.size() > before) {
            errors.resize(before);
            return nullptr;
        }
        return type;
    }

    // int | None: a union of the types
    if (BinOp* op = cast<BinOp>(annotation)) {
        if (op->op == BinaryOperator::BitOr) {
            TypeExpr* left  = resolve_type(op->left, depth + 1);
            TypeExpr* right = resolve_type(op->right, depth + 1);
            if (left == op->left && right == op->right) {
                return annotation;
            }
            return make_union({left, right}, annotation);
        }
    }

    if (Name* name = cast<Name>(annotation)) {
        // range, generator[T], dict_keys[T], ...: the object types of builtins.pyi are types
        // even though their name is not bound (range is the function of the same name)
        if (!protocol_name(annotation).empty()) {
            return annotation;
        }
        // float is f64: the type is named after the native type
        if (BindingEntry* entry = bindings.find(name->id)) {
            // a type parameter is a type variable (PEP 695): the annotation `x: T` resolves to
            // the variable of the parameter, not to an unknown type
            if (entry->type_param) {
                return entry->type;
            }
            BuiltinType* builtin = cast<BuiltinType>(entry->value);
            if (builtin != nullptr && builtin->name != name->id) {
                return make_ref(annotation, str(builtin->name), Type_t());
            }
        }
        // a tuple of unknown elements
        if (str(name->id) == "tuple" && generic_kind(bindings, name) == GenericKind::Tuple) {
            return nullptr;
        }
    }

    if (Subscript* sub = cast<Subscript>(annotation)) {
        if (Name* name = cast<Name>(sub->value)) {
            BindingEntry* entry = bindings.find(name->id);
            // Box[i32]: the instances of a generic class are typed by the class
            ClassDef* cls = entry != nullptr ? cast<ClassDef>(entry->value) : nullptr;
            // InitVar[int] (lib/dataclasses.py): the class says what its subscript is
            if (cls != nullptr && find(cls->body, StringRef("__class_getitem__")) != nullptr) {
                return nullptr;
            }
            if (cls != nullptr && protocol_name(annotation).empty()) {
                // Box[i32]: a generic class of the program keeps its arguments, a class without
                // type parameters is typed by its name
                if (!cls->type_params.empty()) {
                    // the arguments only: resolving the subscript again would resolve `Box[i32]`
                    TypeExpr* param = resolve_type(sub->slice, depth + 1);
                    // the arguments are the types the class was written with: `Box[T]` keeps the
                    // type variable of the parameter of the class, `Box[int]` keeps `int`. A
                    // subscript whose arguments do not resolve (a malformed annotation) is the
                    // class itself, as before
                    if (param != nullptr) {
                        Subscript* result = annotation->new_object<Subscript>();
                        result->value     = sub->value;
                        result->slice     = param;
                        result->ctx       = ExprContext::Load;
                        return result;
                    }
                }
                return make_ref(annotation, str(name->id), Type_t());
            }
            // Iterable[T] (builtins.pyi): the parameter is a type
            if (!protocol_name(annotation).empty()) {
                TypeExpr* param = resolve_type(sub->slice, depth + 1);
                if (param == sub->slice) {
                    return annotation;
                }
                Subscript* result = annotation->new_object<Subscript>();
                result->value     = sub->value;
                result->slice     = param;
                result->ctx       = ExprContext::Load;
                return result;
            }
        }
        // tuple[T, ...]: a tuple of any length, its elements are all T
        if (TupleExpr* params = cast<TupleExpr>(sub->slice)) {
            if (generic_kind(bindings, sub->value) == GenericKind::Tuple && params->elts.size() == 2) {
                Constant* cst = cast<Constant>(params->elts[1]);
                if (cst != nullptr && cst->value.is_type<_Ellipsis>()) {
                    // the element type is not evaluated at the annotation (a name unknown there
                    // is not an error: python does not evaluate the annotation)
                    bool old_unevaluated   = unevaluated_annotation;
                    unevaluated_annotation = true;
                    TypeExpr* elt          = resolve_type(params->elts[0], depth + 1);
                    unevaluated_annotation = old_unevaluated;
                    if (!is_type(elt, depth + 1, LOC)) {
                        return nullptr;
                    }
                    TupleType* type = annotation->new_object<TupleType>();
                    type->types.push_back(elt);
                    type->variadic = true;
                    return type;
                }
            }
        }
    }

    // `-> None`, `x: None`: the None constant stands for its type
    if (Constant* cst = cast<Constant>(annotation)) {
        if (cst->value.is_type<_None>()) {
            return None_t();
        }
    }

    GenericKind      kind = generic_kind(bindings, annotation);
    Array<ExprNode*> params;

    if (Subscript* sub = cast<Subscript>(annotation)) {
        kind = generic_kind(bindings, sub->value);

        if (TupleExpr* tuple = cast<TupleExpr>(sub->slice)) {
            params = tuple->elts;
        } else if (sub->slice != nullptr) {
            params.push_back(sub->slice);
        }
    }

    if (kind == GenericKind::None) {
        return annotation;
    }

    // tuple[*Ts], tuple[int, *tuple[str, ...]]: any number of elements, not modeled
    // (Callable[[*Ts], R] is: its arguments are unknown, see below)
    auto unpacks = [](Array<ExprNode*> const& elts) {
        for (ExprNode* elt: elts) {
            if (elt != nullptr && elt->kind == NodeKind::Starred) {
                return true;
            }
        }
        return false;
    };
    if (kind != GenericKind::Callable && unpacks(params)) {
        return nullptr;
    }

    // Resolve the type parameters, invalid parameters are reported by is_type
    auto param = [&](int i) -> TypeExpr* {
        if (i >= params.size()) {
            return nullptr;
        }
        TypeExpr* type = resolve_type(params[i], depth + 1);
        if (!is_type(type, depth + 1, LOC, false)) {
            return nullptr;
        }
        return type;
    };

    switch (kind) {
    case GenericKind::Array: {
        ArrayType* type = annotation->new_object<ArrayType>();
        type->value     = param(0);
        return type;
    }
    case GenericKind::Set: {
        SetType* type = annotation->new_object<SetType>();
        type->value   = param(0);
        return type;
    }
    case GenericKind::Dict: {
        DictType* type = annotation->new_object<DictType>();
        type->key      = param(0);
        type->value    = param(1);
        return type;
    }
    case GenericKind::Tuple: {
        TupleType* type = annotation->new_object<TupleType>();
        for (int i = 0; i < params.size(); i++) {
            type->types.push_back(param(i));
        }
        return type;
    }
    case GenericKind::Callable: {
        // Callable[[A, B], R]: the arguments and the return type; Callable[..., R]: any number
        // of arguments of any type (the arguments are not known, the return type is)
        auto ellipsis = [](ExprNode* e) {
            Constant* constant = e != nullptr ? cast<Constant>(e) : nullptr;
            return constant != nullptr && constant->value.is_type<_Ellipsis>();
        };
        ExprNode* params_t = params.size() == 2 ? params[0] : nullptr;
        ListExpr* args     = params_t != nullptr ? cast<ListExpr>(params_t) : nullptr;
        // Callable[..., R], Callable[[...], R] and Callable[[*Ts], R]: the arguments are not known
        bool variadic = params_t != nullptr &&
                        (args == nullptr || unpacks(args->elts) || ellipsis(params_t) ||
                         (args->elts.size() == 1 && ellipsis(args->elts[0])));
        if (args == nullptr && !variadic) {
            return nullptr;  // a malformed annotation: the type is unknown
        }
        Arrow* type = annotation->new_object<Arrow>();
        type->variadic = variadic;
        if (!variadic) {
            for (ExprNode* arg: args->elts) {
                TypeExpr* arg_t = resolve_type(arg, depth + 1);
                type->args.push_back(is_type(arg_t, depth + 1, LOC, false) ? arg_t : nullptr);
            }
        }
        type->returns = param(1);
        return type;
    }
    default: break;
    }
    return annotation;
}

TypeExpr* SemanticAnalyser::element_type(TypeExpr* container) {
    if (container == nullptr) {
        return nullptr;
    }

    switch (container->kind) {
    case NodeKind::ArrayType: return cast<ArrayType>(container)->value;
    case NodeKind::SetType: return cast<SetType>(container)->value;
    // iterating over a dictionary yields its keys
    case NodeKind::DictType: return cast<DictType>(container)->key;
    case NodeKind::TupleType: {
        // only homogeneous tuples have a known element type
        TupleType* tuple = cast<TupleType>(container);
        if (tuple->variadic) {
            return tuple->types.empty() ? nullptr : tuple->types[0];
        }
        TypeExpr*  type  = nullptr;
        for (int i = 0; i < tuple->types.size(); i++) {
            if (i == 0) {
                type = tuple->types[i];
            } else if (!equal(type, tuple->types[i])) {
                return nullptr;
            }
        }
        return type;
    }
    case NodeKind::Name: {
        // iterating over a string yields strings
        if (str(cast<Name>(container)->id) == "str") {
            return container;
        }
        return nullptr;
    }
    default: break;
    }
    return nullptr;
}

TypeExpr* SemanticAnalyser::iterated_type(ExprNode* iter, TypeExpr* iter_t, int depth) {
    if (iter_t == nullptr) {
        return nullptr;
    }

    // Builtin containers, iterators
    if (TypeExpr* elt_t = element_type(iter_t)) {
        return elt_t;
    }
    if (TypeExpr* elt_t = protocol_param(iter_t)) {
        return elt_t;
    }

    // Calling a generator that is not analysed yet: `def gen() -> i32: yield 1` produces i32
    if (Call* call = cast<Call>(iter)) {
        if (Name* fun = cast<Name>(call->func)) {
            if (BindingEntry* entry = bindings.find(fun->id)) {
                FunctionDef* def = cast<FunctionDef>(entry->value);
                if (def != nullptr && def->generator) {
                    return iter_t;
                }
            }
        }
    }
    if (TypeExpr* elt_t = elements_of(iter_t)) {
        return elt_t;
    }

    // Object implementing __iter__ + __next__
    ClassDef*    cls  = nullptr;
    FunctionDef* next = nullptr;
    std::tie(cls, next) = find_method(iter_t, "__next__", depth);
    if (next != nullptr && next->type != nullptr) {
        return next->type->returns;
    }
    return nullptr;
}

void SemanticAnalyser::bind_target(ExprNode* target, ExprNode* value, TypeExpr* type, int depth) {
    if (target == nullptr) {
        return;
    }

    // the target of the statement that binds a name is the declaration of it: the binding entry
    // of a name holds the *value* of its statement, so the report of the "one name, one type"
    // rule cannot find the declaration of the name in it afterwards. The target of a binding of
    // a name is recorded here, `add_name` drops the marks of the name when it binds it (the mark
    // of the first declaration is the record of the binding that gave the name its type)
    if (Node* name_target = binding_target(target); name_target != nullptr) {
        if (Name* name = cast<Name>(name_target); name != nullptr) {
            mark_first_declaration(name->id, name_target);
        }
    }

    switch (target->kind) {
    case NodeKind::Name: {
        add_name(target, value, type);
        return;
    }
    case NodeKind::TupleExpr:
    case NodeKind::ListExpr: {
        Array<ExprNode*>& elts = target->kind == NodeKind::TupleExpr
                                     ? cast<TupleExpr>(target)->elts
                                     : cast<ListExpr>(target)->elts;

        TupleType* tuple     = cast<TupleType>(type);
        int        starred   = -1;
        int        elt_count = int(elts.size());

        for (int i = 0; i < elt_count; i++) {
            if (elts[i]->kind == NodeKind::Starred) {
                starred = i;
            }
        }

        // Check the number of values to unpack when it is known
        // (a tuple of any length, tuple[T, ...], has no known number of elements)
        if (tuple != nullptr && !tuple->variadic) {
            int value_count = int(tuple->types.size());

            if (starred == -1 && value_count != elt_count) {
                SEMA_ERROR(target,
                           ValueError,
                           fmt::format("expected {} values to unpack, got {}",
                                       elt_count,
                                       value_count));
            } else if (starred != -1 && value_count < elt_count - 1) {
                SEMA_ERROR(target,
                           ValueError,
                           fmt::format("expected at least {} values to unpack, got {}",
                                       elt_count - 1,
                                       value_count));
            }
        }

        for (int i = 0; i < elt_count; i++) {
            ExprNode* elt    = elts[i];
            TypeExpr* elt_t  = nullptr;

            if (tuple != nullptr) {
                // index from the end after the starred expression
                int idx = i;
                if (starred != -1 && i > starred) {
                    idx = int(tuple->types.size()) - (elt_count - i);
                }

                if (i == starred) {
                    // a, *b = 1, 2, 3 => b: Array[i32]
                    // the element type is known if the captured values are homogeneous
                    ArrayType* rest = elt->new_object<ArrayType>();
                    if (tuple->variadic) {
                        rest->value = element_type(tuple);
                    } else {
                        int       rest_count = int(tuple->types.size()) - (elt_count - 1);
                        TupleType captured;
                        for (int k = 0; k < rest_count; k++) {
                            captured.types.push_back(tuple->types[starred + k]);
                        }
                        rest->value = element_type(&captured);
                    }
                    elt_t = rest;
                } else if (idx >= 0 && idx < tuple->types.size()) {
                    elt_t = tuple->types[idx];
                }
            } else {
                elt_t = element_type(type);

                if (i == starred) {
                    ArrayType* rest = elt->new_object<ArrayType>();
                    rest->value     = elt_t;
                    elt_t           = rest;
                }
            }

            bind_target(elt, nullptr, elt_t, depth);
        }
        return;
    }
    case NodeKind::Starred: {
        bind_target(cast<Starred>(target)->value, value, type, depth);
        return;
    }
    case NodeKind::Attribute: {
        Attribute* attr = cast<Attribute>(target);
        auto*      attr_t = attribute_assign(attr, depth, type);
        if (attr_t != nullptr && type != nullptr) {
            typecheck(target, attr_t, value, type, LOC);
        }
        return;
    }
    case NodeKind::Subscript: {
        // a[i] = value: the value must match the element type
        TypeExpr* elt_t = exec_with_ctx(ExprContext::Store, target, depth);

        // xs = [1]; xs[0] = "a": the element type inferred for a variable without annotation
        // does not restrict what is stored (python containers hold anything)
        Name*               var   = cast<Name>(cast<Subscript>(target)->value);
        BindingEntry const* entry = var != nullptr ? lookup(var) : nullptr;
        bool                typed = entry != nullptr && entry->annotated;

        if (typed && elt_t != nullptr && type != nullptr) {
            typecheck(target, elt_t, value, type, LOC);
        }
        return;
    }
    default:
        kwerror(semalog, "Assignment to an unsupported expression {}", str(target->kind));
        exec(target, depth);
    }
}

bool SemanticAnalyser::is_type(TypeExpr* type, int depth, lython::CodeLocation const& loc, bool report) {
    // an annotation sema cannot resolve (an unknown name was reported, a name of an unknown
    // module): the annotation is not used
    if (type == nullptr) {
        return false;
    }
    // Iterator[T] (builtins.pyi): the protocols are not names of the program
    if (!protocol_name(type).empty()) {
        return true;
    }
    TypeExpr* value_t_t = exec(type, depth);
    if (value_t_t == nullptr) {
        return false;
    }

    // a value where a type is expected: not one, and not an error (an annotation is any
    // expression python accepts)
    if (!report) {
        return compatible(value_t_t, Type_t());
    }
    return typecheck(type,       // int
                     value_t_t,  // Type
                     nullptr,    //
                     Type_t(),   // Type
                     loc);
}

Tuple<ClassDef*, FunctionDef*>
SemanticAnalyser::find_method(TypeExpr* class_type, String const& methodname, int depth) {
    ClassDef* cls = get_class(class_type, depth);

    if (cls == nullptr) {
        return std::make_tuple(nullptr, nullptr);
    }

    TypeExpr* op_type = nullptr;

    return std::make_tuple(cls, cast<FunctionDef>(getattr(cls, methodname, op_type)));
}

// classname.__and__
String SemanticAnalyser::operator_function(TypeExpr* expr_t, StringRef op) {
    if (expr_t == nullptr) {
        return "";
    }

    auto*     cls_ref  = cast<Name>(expr_t);
    ClassDef* expr_cls = cast<ClassDef>(load_name(cls_ref));

    if (expr_cls != nullptr) {
        return join(".", Array<String>{expr_cls->cls_namespace, String(StringView(op))});
    }

    return "";
}

// `a and b`, `a or b`: every value has a truth value, the result is one of the operands
// (python does not let a class overload `and` / `or`)
TypeExpr* SemanticAnalyser::boolop(BoolOp* n, int depth) {
    Array<TypeExpr*> types;
    for (ExprNode* value: n->values) {
        types.push_back(exec(value, depth));
    }

    // bool and bool: the native operator of the tree evaluator
    if (types.size() == 2 && types[0] != nullptr && types[1] != nullptr) {
        String signature = join("-", Array<String>{str(n->op), str(types[0]), str(types[1])});
        n->native_operator = get_native_bool_operation(signature);
    }

    // the operands have the same type: the result has it too
    TypeExpr* result = types.empty() ? nullptr : types[0];
    for (TypeExpr* type: types) {
        if (result == nullptr || type == nullptr || !equal(result, type)) {
            return nullptr;
        }
    }
    return result;
}
TypeExpr* SemanticAnalyser::namedexpr(NamedExpr* n, int depth) {
    check_namedexpr(n);
    auto* value_t = exec(n->value, depth);
    add_name(n->target, n->value, value_t);
    // in a comprehension the name is bound in the enclosing scope (PEP 572): it outlives the
    // scope of the comprehension (bound again when the comprehension closes)
    if (block_kind() == CodeBlock::Comprehension || block_kind() == CodeBlock::GeneratorExp) {
        comprehension_walrus.push_back({n->target, value_t});
    }
    return value_t;
}

void SemanticAnalyser::bind_comprehension_walrus(std::size_t mark) {
    // still in a comprehension: the enclosing one binds them when it closes
    if (block_kind() == CodeBlock::Comprehension || block_kind() == CodeBlock::GeneratorExp) {
        return;
    }
    for (std::size_t i = mark; i < comprehension_walrus.size(); i++) {
        add_name(comprehension_walrus[i].first, nullptr, comprehension_walrus[i].second);
    }
    comprehension_walrus.resize(mark);
}

TypeExpr* SemanticAnalyser::resolve_variable(ExprNode* node) {

    Name* name = cast<Name>(node);

    if (name != nullptr) {
        lyassert(bindings.bindings.size() > 0, "");
        int last = int(bindings.bindings.size()) - 1;

        for (int i = last; i >= 0; i--) {
            BindingEntry const& entry = bindings.bindings[i];
            if (name->id == entry.name) {
                return (ExprNode*)entry.value;
            }
        }

        // lyassert(name->varid >= 0, "Type need to be resolved");
        // return static_cast<TypeExpr*>(bindings.get_value(name->varid));
    }

    return nullptr;
}

// the method of a comparison when the operands are swapped (a < b is b > a)
static const char* reflected_comparison(CmpOperator op) {
    switch (op) {
    case CmpOperator::Lt: return "__gt__";
    case CmpOperator::LtE: return "__ge__";
    case CmpOperator::Gt: return "__lt__";
    case CmpOperator::GtE: return "__le__";
    default: return "";
    }
}

TypeExpr* SemanticAnalyser::compare(Compare* n, int depth) {

    auto* prev_t = exec(n->left, depth);
    auto* prev   = n->left;

    // the type has the method (a builtin type through builtins.pyi, a class of the program);
    // an unknown or open type might
    auto has_method = [&](TypeExpr* type, String const& method) -> bool {
        String kind = stub_type_name(type);
        if (!kind.empty()) {
            return builtin_stub().find_method(kind, method) != nullptr;
        }
        ClassDef* cls = find_class(type);
        if (cls == nullptr) {
            return !equal(type, None_t());
        }
        return open_class(cls) || cls->get_attribute(StringRef(method)) != -1;
    };

    for (int i = 0; i < n->ops.size(); i++) {
        auto  op    = n->ops[i];
        auto* cmp   = n->comparators[i];
        auto* cmp_t = exec(cmp, depth);

        // Check if we have a native function to handle this
        String signature = join(String("-"), Array<String>{str(op), str(prev_t), str(cmp_t)});

        // TODO: get return type
        auto handler = get_native_cmp_operation(signature);
        n->native_operator.push_back(handler);

        // unknown types are not checked; identity and equality are defined for every object
        bool supported = handler != nullptr || prev_t == nullptr || cmp_t == nullptr ||
                         in(op, CmpOperator::Is, CmpOperator::IsNot, CmpOperator::Eq, CmpOperator::NotEq);

        if (!supported) {
            if (in(op, CmpOperator::In, CmpOperator::NotIn)) {
                // a in container: the elements are compared with ==, a value of any type can
                // be looked up in a builtin container (`"a" in [1, 2]` is False)
                TypeExpr* elt_t = element_type(cmp_t);
                if (elt_t != nullptr && container_name(cmp_t) != "str") {
                    supported = true;
                } else {
                    supported = has_method(cmp_t, "__contains__") || has_method(cmp_t, "__iter__") ||
                                has_method(cmp_t, "__getitem__");
                }
            } else {
                // a < b: a.__lt__(b), else b.__gt__(a)
                // the keys / items views of dict (typed Iterable) are ordered like sets
                supported = has_method(prev_t, String(operator_magic_name(op))) ||
                            has_method(cmp_t, reflected_comparison(op)) ||
                            (protocol_name(prev_t) == "Iterable" && protocol_name(cmp_t) == "Iterable");
            }
        }

        if (!supported) {
            SEMA_ERROR(n, UnsupportedOperand, str(op), prev_t, cmp_t);
        }

        // --
        prev   = cmp;
        prev_t = cmp_t;
    }

    return make_ref(n, "bool", Type_t());
}

// Name of the method implementing a binary operator: `__add__` (`__radd__` when reflected)
static String binary_magic(BinaryOperator op, bool reflected) {
    const char* name = nullptr;
    switch (op) {
    case BinaryOperator::Add: name = "add"; break;
    case BinaryOperator::Sub: name = "sub"; break;
    case BinaryOperator::Mult: name = "mul"; break;
    case BinaryOperator::MatMult: name = "matmul"; break;
    case BinaryOperator::Div: name = "truediv"; break;
    case BinaryOperator::Mod: name = "mod"; break;
    case BinaryOperator::Pow: name = "pow"; break;
    case BinaryOperator::LShift: name = "lshift"; break;
    case BinaryOperator::RShift: name = "rshift"; break;
    case BinaryOperator::BitOr: name = "or"; break;
    case BinaryOperator::BitXor: name = "xor"; break;
    case BinaryOperator::BitAnd: name = "and"; break;
    case BinaryOperator::FloorDiv: name = "floordiv"; break;
    default: return String();
    }
    return String(reflected ? "__r" : "__") + name + "__";
}

// The return type of `self.method(other)` when `other` is accepted by the method,
// `found` tells if the class defines the method
TypeExpr* SemanticAnalyser::operator_method(
    TypeExpr* self_t, String const& method, TypeExpr* other_t, bool& found, bool& accepted) {
    found    = false;
    accepted = false;
    if (method.empty() || find_class(self_t) == nullptr) {
        return nullptr;
    }

    ClassDef*    cls = nullptr;
    FunctionDef* fun = nullptr;
    std::tie(cls, fun) = find_method(self_t, method, 0);
    if (fun == nullptr) {
        return nullptr;
    }

    found        = true;
    Arrow* arrow = cast<Arrow>(fun->type);
    if (arrow == nullptr) {
        accepted = true;  // not analysed yet, nothing to check
        return nullptr;
    }

    // (self, other) -> returns
    if (arrow->args.size() >= 2) {
        accepted = arrow->args[1] == nullptr || other_t == nullptr || compatible(arrow->args[1], other_t);
    } else {
        accepted = other_t == nullptr;  // __neg__(self)
    }
    return arrow->returns;
}

TypeExpr* SemanticAnalyser::binop(BinOp* n, int depth) {
    // a + b + c + ...: the left operands that are binary operations are analysed by a loop, a
    // sum of thousands of terms does not recurse once per term
    Array<BinOp*> chain;
    for (BinOp* node = n; node != nullptr; node = cast<BinOp>(node->left)) {
        chain.push_back(node);
    }

    TypeExpr* lhs_t = exec(chain[chain.size() - 1]->left, depth);
    for (int i = int(chain.size()) - 1; i >= 0; i--) {
        TypeExpr* rhs_t = exec(chain[i]->right, depth);
        lhs_t           = binop_type(chain[i], lhs_t, rhs_t, depth);
    }
    return lhs_t;
}

TypeExpr* SemanticAnalyser::binop_type(BinOp* n, TypeExpr* lhs_t, TypeExpr* rhs_t, int depth) {
    // int | None: a union type
    if (n->op == BinaryOperator::BitOr && (equal(lhs_t, Type_t()) || equal(rhs_t, Type_t()))) {
        return Type_t();
    }

    // Unknown types (unannotated arguments, unresolved names) cannot be checked, the result is
    // unknown too (`path / "a"` is not a str because "a" is)
    if (lhs_t == nullptr || rhs_t == nullptr) {
        return nullptr;
    }

    // `Any` on one side: the value holds values of several types, the operation is not checked
    // (the result is `Any` too)
    if (type_is_any(lhs_t) || type_is_any(rhs_t)) {
        return lhs_t != nullptr ? lhs_t : rhs_t;
    }

    // a type variable (PEP 695) on one side: its content is bound at the call, sema does not
    // know which operators it has (`n * fact(n - 1)` of a generic function is not checked)
    if (lhs_t->kind == NodeKind::TypeVarType || rhs_t->kind == NodeKind::TypeVarType) {
        return lhs_t->kind == NodeKind::TypeVarType ? rhs_t : lhs_t;
    }

    // User defined types: lhs.__add__(rhs), then rhs.__radd__(lhs)
    if (find_class(lhs_t) != nullptr || find_class(rhs_t) != nullptr) {
        bool found    = false;
        bool accepted = false;

        TypeExpr* result = operator_method(lhs_t, binary_magic(n->op, false), rhs_t, found, accepted);
        if (accepted) {
            return result;
        }

        bool rfound = false;
        result      = operator_method(rhs_t, binary_magic(n->op, true), lhs_t, rfound, accepted);
        if (accepted) {
            return result;
        }

        // class S(str): the operators of the builtin base
        ClassDef* lhs_cls  = find_class(lhs_t);
        ClassDef* rhs_cls  = find_class(rhs_t);
        TypeExpr* lhs_base = lhs_cls != nullptr ? builtin_base(lhs_cls) : nullptr;
        TypeExpr* rhs_base = rhs_cls != nullptr ? builtin_base(rhs_cls) : nullptr;
        if (lhs_base != nullptr || rhs_base != nullptr) {
            TypeExpr* l = lhs_base != nullptr ? lhs_base : lhs_t;
            TypeExpr* r = rhs_base != nullptr ? rhs_base : rhs_t;
            if (find_class(l) == nullptr && find_class(r) == nullptr) {
                if (TypeExpr* base_result = builtin_binop_type(n, n->op, l, r)) {
                    return base_result;
                }
            }
        }
        // a class sema cannot see through (unknown bases, metaclass, __getattr__)
        if ((lhs_cls != nullptr && open_class(lhs_cls)) || (rhs_cls != nullptr && open_class(rhs_cls))) {
            if (!found && !rfound) {
                return nullptr;
            }
        }

        SEMA_ERROR(n, UnsupportedOperand, str(n->op), lhs_t, rhs_t);
        return nullptr;
    }

    TypeExpr* result = builtin_binop_type(n, n->op, lhs_t, rhs_t);
    if (result == nullptr) {
        TypeExpr* stub_result = nullptr;
        if (stub_binop(n, binary_magic(n->op, false), binary_magic(n->op, true), lhs_t, rhs_t, stub_result, depth)) {
            return stub_result;
        }
        SEMA_ERROR(n, UnsupportedOperand, str(n->op), lhs_t, rhs_t);
        return nullptr;
    }

    TypeExpr*    type = resolve_variable(lhs_t);
    BuiltinType* blt  = cast<BuiltinType>(type);

    // Builtin type, all the operations are known
    if (blt) {
        String signature = join(String("-"), Array<String>{str(n->op), str(lhs_t), str(rhs_t)});

        kwdebug(semalog, "signature: {}", signature);
        n->native_operator = get_native_binary_operation(signature);
    }
    return result;
}

// Rank of the numeric types: mixing them gives the larger one, floats win over integers
static int numeric_rank(TypeExpr* type) {
    // int (python's integer) is wider than the fixed width integers
    static const char* ranks[] = {"bool", "u8", "i8", "u16", "i16", "u32", "i32", "u64", "i64", "int", "f32", "f64"};
    Name* name = cast<Name>(type);
    if (name == nullptr) {
        return -1;
    }
    String id = str(name->id);
    for (int i = 0; i < int(sizeof(ranks) / sizeof(ranks[0])); i++) {
        if (id == ranks[i]) {
            return i;
        }
    }
    return -1;
}

// Result of `lhs op rhs` for the builtin types (python semantics), nullptr when unsupported
TypeExpr* SemanticAnalyser::builtin_binop_type(Node* n, BinaryOperator op, TypeExpr* lhs_t, TypeExpr* rhs_t) {
    int lrank = numeric_rank(lhs_t);
    int rrank = numeric_rank(rhs_t);
    int f32   = 10;  // rank of the first float type

    // numbers: int op float is a float, `/` is always a float division
    if (lrank >= 0 && rrank >= 0) {
        bool bitwise = in(op, BinaryOperator::LShift, BinaryOperator::RShift,
                          BinaryOperator::BitOr, BinaryOperator::BitXor, BinaryOperator::BitAnd);
        if (bitwise) {
            if (lrank >= f32 || rrank >= f32) {
                return nullptr;  // floats have no bitwise operators
            }
            // bool & bool is a bool
            return lrank >= rrank ? lhs_t : rhs_t;
        }

        TypeExpr* wider = lrank >= rrank ? lhs_t : rhs_t;
        if (op == BinaryOperator::Div && std::max(lrank, rrank) < f32) {
            return make_ref(n, "f64", Type_t());
        }
        // True + True is an int
        if (std::max(lrank, rrank) == 0) {
            return make_ref(n, "i32", Type_t());
        }
        return wider;
    }

    String lname = container_name(lhs_t);
    String rname = container_name(rhs_t);

    // sequences: concatenation and repetition
    if (op == BinaryOperator::Add && !lname.empty() && lname == rname && lname != "dict" &&
        lname != "set") {
        return equal(lhs_t, rhs_t) || lname != "tuple" ? lhs_t : nullptr;
    }
    if (op == BinaryOperator::Mult) {
        bool lseq = lname == "list" || lname == "str" || lname == "bytes" || lname == "tuple";
        bool rseq = rname == "list" || rname == "str" || rname == "bytes" || rname == "tuple";
        if (lseq && rrank >= 0 && rrank < f32) {
            return lhs_t;
        }
        if (rseq && lrank >= 0 && lrank < f32) {
            return rhs_t;
        }
    }
    // "%d" % x: printf style formatting
    if (op == BinaryOperator::Mod && (lname == "str" || lname == "bytes")) {
        return lhs_t;
    }
    // sets: | & - ^
    if (lname == "set" && rname == "set" &&
        in(op, BinaryOperator::BitOr, BinaryOperator::BitAnd, BinaryOperator::Sub, BinaryOperator::BitXor)) {
        return lhs_t;
    }
    // dicts: d1 | d2
    if (lname == "dict" && rname == "dict" && op == BinaryOperator::BitOr) {
        return lhs_t;
    }

    // other types (not modeled): same types, result is that type
    if (lname.empty() && rname.empty() && lrank < 0 && rrank < 0 && equal(lhs_t, rhs_t)) {
        return lhs_t;
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::unaryop(UnaryOp* n, int depth) {
    auto* expr_t = exec(n->operand, depth);

    // every value has a truth value
    if (n->op == UnaryOperator::Not) {
        String signature   = join("-", Array<String>{str(n->op), str(expr_t)});
        n->native_operator = get_native_unary_operation(signature);
        return make_ref(n, "bool", Type_t());
    }
    if (expr_t == nullptr) {
        return nullptr;
    }

    String method;
    switch (n->op) {
    case UnaryOperator::USub: method = "__neg__"; break;
    case UnaryOperator::UAdd: method = "__pos__"; break;
    case UnaryOperator::Invert: method = "__invert__"; break;
    default: break;
    }

    // User defined types: -x calls x.__neg__()
    if (ClassDef* cls = find_class(expr_t)) {
        bool      found    = false;
        bool      accepted = false;
        TypeExpr* result   = operator_method(expr_t, method, nullptr, found, accepted);
        if (!found && !open_class(cls)) {
            SEMA_ERROR(n, UnsupportedOperand, str(n->op), expr_t, nullptr);
        }
        return result;
    }

    String signature = join("-", Array<String>{str(n->op), str(expr_t)});

    Function handler   = get_native_unary_operation(signature);
    n->native_operator = handler;
    if (handler) {
        // FIXME: the result of builtin operators is the type of the operand
        return expr_t;
    }

    // the builtin types (builtins.pyi): -True is an int
    String kind = stub_type_name(expr_t);
    if (!kind.empty()) {
        if (builtin_stub().find_method(kind, method) == nullptr) {
            SEMA_ERROR(n, UnsupportedOperand, str(n->op), expr_t, nullptr);
            return nullptr;
        }
        return kind == "bool" ? make_ref(n, "int", Type_t()) : expr_t;
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::lambda(Lambda* n, int depth) {
    // a lambda is a function: `yield` makes it a generator, its body runs when it is called
    // (it can use the module names bound later), loops around it cannot be broken from it
    Scope    scope(bindings);
    PopGuard fscope(function_scopes, int(bindings.bindings.size()));
    PopGuard fscope_reported(scope_reported, Array<StringRef>());
    PopGuard fscope_open(scope_open_names, Array<StringRef>());
    PopGuard ctx(semactx, SemaContext());
    PopGuard returns(return_types, Array<TypeExpr*>());
    PopGuard loops(loop_depth, 0);
    PopGuard stars(except_star_depth, 0);

    auto* funtype = n->new_object<Arrow>();
    funtype->lambda = n;
    PopGuard funtypes(function_types, funtype);
    check_unique_arguments(n->args, n);
    add_arguments(n->args, funtype, nullptr, depth);

    CodeBlock block;
    block.kind = CodeBlock::Function;
    block.node = n;
    PopGuard blocks(code_blocks, block);
    auto* type       = exec(n->body, depth);
    funtype->returns = get_context().yield ? nullptr : type;
    // a lambda whose body yields is a generator function: a call of it is `generator[T]`
    n->generator = get_context().yield;
    n->type      = funtype;
    return funtype;
}
TypeExpr* SemanticAnalyser::ifexp(IfExp* n, int depth) {
    // every value has a truth value
    exec(n->test, depth);
    auto* body_t   = exec(n->body, depth);
    auto* orelse_t = exec(n->orelse, depth);

    // a if c else b: one of the two
    if (body_t == nullptr || orelse_t == nullptr) {
        return nullptr;
    }
    if (compatible(body_t, orelse_t)) {
        return body_t;
    }
    if (compatible(orelse_t, body_t)) {
        return orelse_t;
    }
    return make_union({body_t, orelse_t}, n);
}
// The element type of a literal: python containers are heterogeneous, `[1, "a"]` is a list of
// unknown elements (the type the elements agree on, a base class of them, otherwise unknown)
struct ElementJoin {
    TypeExpr* type  = nullptr;
    bool      mixed = false;

    void add(SemanticAnalyser& sema, TypeExpr* elt) {
        if (mixed || elt == nullptr) {
            return;
        }
        if (type == nullptr || sema.compatible(elt, type)) {
            type = elt;  // the first type, or a base class of the types so far
        } else if (!sema.compatible(type, elt)) {
            type  = nullptr;
            mixed = true;
        }
    }
};

TypeExpr* SemanticAnalyser::dictexpr(DictExpr* n, int depth) {
    ElementJoin keys;
    ElementJoin values;

    for (int i = 0; i < n->keys.size(); i++) {
        if (n->keys[i] == nullptr) {
            // {**other}: the key and value types of the unpacked dict
            DictType* other = cast<DictType>(exec(n->values[i], depth));
            if (other != nullptr) {
                keys.add(*this, other->key);
                values.add(*this, other->value);
            }
            continue;
        }
        keys.add(*this, exec(n->keys[i], depth));
        values.add(*this, exec(n->values[i], depth));
    }

    DictType* type = n->new_object<DictType>();
    type->key      = keys.type;
    type->value    = values.type;
    return type;
}
TypeExpr* SemanticAnalyser::setexpr(SetExpr* n, int depth) {
    ElementJoin values;
    for (int i = 0; i < n->elts.size(); i++) {
        values.add(*this, exec_element(n->elts[i], depth));
    }

    SetType* type = n->new_object<SetType>();
    type->value   = values.type;
    return type;
}
static void collect_target_names(ExprNode* target, Array<StringRef>& out);

void SemanticAnalyser::exec_generators(Array<Comprehension>& generators, int depth, ExprNode* comprehension) {
    CodeBlock block;
    block.kind = comprehension->kind == NodeKind::GeneratorExp ? CodeBlock::GeneratorExp : CodeBlock::Comprehension;
    block.node = comprehension;

    for (int i = 0; i < int(generators.size()); i++) {
        Comprehension& gen = generators[i];
        // the iterable is evaluated before the target is bound, the first one in the
        // enclosing block (python evaluates it before calling the comprehension)
        // (an index: the blocks pushed while the iterable is analysed can move the array)
        int iter_block = int(code_blocks.size()) - 1;
        if (iter_block >= 0) {
            code_blocks[iter_block].iter_expr += 1;
        }
        TypeExpr* iter_t = exec(gen.iter, depth);
        if (iter_block >= 0) {
            code_blocks[iter_block].iter_expr -= 1;
        }
        if (i == 0) {
            code_blocks.push_back(block);
        }
        if (gen.is_async) {
            current_block()->async = true;
        }
        collect_target_names(gen.target, current_block()->targets);
        check_target(gen.target, TargetUse::Store);

        // the comprehension variables have their own scope
        comprehension_targets += 1;
        bind_target(gen.target, nullptr, iterated_type(gen.iter, iter_t, depth), depth);
        comprehension_targets -= 1;

        for (auto* if_: gen.ifs) {
            exec(if_, depth);
        }
    }
    if (generators.empty()) {
        code_blocks.push_back(block);
    }
}

// python 3.12: a list, set or dict comprehension using `await` / `async for` is an asynchronous
// comprehension, it is only allowed in an async function or another comprehension (which
// becomes asynchronous); a generator expression is an asynchronous generator anywhere
void SemanticAnalyser::close_comprehension(ExprNode* n) {
    CodeBlock block = code_blocks[code_blocks.size() - 1];
    code_blocks.pop_back();

    if (!block.async || block.kind == CodeBlock::GeneratorExp) {
        return;
    }
    CodeBlock* enclosing = current_block();
    if (enclosing != nullptr && (enclosing->kind == CodeBlock::Comprehension ||
                                 enclosing->kind == CodeBlock::GeneratorExp)) {
        enclosing->async = true;
        return;
    }
    if (enclosing == nullptr || enclosing->kind != CodeBlock::Function || !enclosing->async) {
        SEMA_ERROR(n, SemaSyntaxError, "asynchronous comprehension outside of an asynchronous function");
    }
}

TypeExpr* SemanticAnalyser::listcomp(ListComp* n, int depth) {
    std::size_t walrus = comprehension_walrus.size();
    TypeExpr*   result = nullptr;
    {
        Scope scope(bindings);
        exec_generators(n->generators, depth, n);

        auto* val_type = exec(n->elt, depth);

        auto* type  = n->new_object<ArrayType>();
        type->value = val_type;
        close_comprehension(n);
        result = type;
    }
    bind_comprehension_walrus(walrus);
    return result;
}
TypeExpr* SemanticAnalyser::generateexpr(GeneratorExp* n, int depth) {
    std::size_t walrus = comprehension_walrus.size();
    TypeExpr*   result = nullptr;
    {
        Scope scope(bindings);
        exec_generators(n->generators, depth, n);

        auto* val_type = exec(n->elt, depth);
        // an asynchronous generator expression is an async iterator (not modeled)
        bool  async    = current_block()->async;
        auto* type     = async ? nullptr : make_object_type("generator", val_type, n);
        close_comprehension(n);
        result = type;
    }
    bind_comprehension_walrus(walrus);
    return result;
}
TypeExpr* SemanticAnalyser::setcomp(SetComp* n, int depth) {
    std::size_t walrus = comprehension_walrus.size();
    TypeExpr*   result = nullptr;
    {
        Scope scope(bindings);
        exec_generators(n->generators, depth, n);

        auto* val_type = exec(n->elt, depth);

        auto* type  = n->new_object<SetType>();
        type->value = val_type;
        close_comprehension(n);
        result = type;
    }
    bind_comprehension_walrus(walrus);
    return result;
}

TypeExpr* SemanticAnalyser::dictcomp(DictComp* n, int depth) {
    std::size_t walrus = comprehension_walrus.size();
    TypeExpr*   result = nullptr;
    {
        Scope scope(bindings);
        exec_generators(n->generators, depth, n);

        auto* key_type = exec(n->key, depth);
        auto* val_type = exec(n->value, depth);

        auto* type  = n->new_object<DictType>();
        type->key   = key_type;
        type->value = val_type;
        close_comprehension(n);
        result = type;
    }
    bind_comprehension_walrus(walrus);
    return result;
}
TypeExpr* SemanticAnalyser::await(Await* n, int depth) {
    switch (block_kind()) {
    // the comprehension becomes asynchronous (checked when it is closed)
    case CodeBlock::Comprehension:
    case CodeBlock::GeneratorExp: current_block()->async = true; break;
    case CodeBlock::Module:
    case CodeBlock::Class: SEMA_ERROR(n, SemaSyntaxError, "'await' outside function"); break;
    case CodeBlock::Function:
        if (!current_block()->async) {
            SEMA_ERROR(n, SemaSyntaxError, "'await' outside async function");
        }
        break;
    }
    TypeExpr* value_t = exec(n->value, depth);
    // await coroutine[T]: T
    if (protocol_name(value_t) == "coroutine") {
        return protocol_param(value_t);
    }
    // an awaitable sema does not model (a future, a task, an object with __await__)
    if (value_t != nullptr && !protocol_name(value_t).empty()) {
        return nullptr;
    }
    return value_t;
}

// `yield` / `yield from` must be in a function, not in a comprehension
bool SemanticAnalyser::check_yield_block(ExprNode* n) {
    switch (block_kind()) {
    case CodeBlock::Module:
    case CodeBlock::Class: SEMA_ERROR(n, SemaSyntaxError, "'yield' outside function"); return false;
    case CodeBlock::Comprehension: {
        const char* what = "list comprehension";
        Node*       comp = current_block()->node;
        if (comp != nullptr && comp->kind == NodeKind::SetComp) {
            what = "set comprehension";
        } else if (comp != nullptr && comp->kind == NodeKind::DictComp) {
            what = "dict comprehension";
        }
        SEMA_ERROR(n, SemaSyntaxError, fmt::format("'yield' inside {}", what));
        return false;
    }
    case CodeBlock::GeneratorExp:
        SEMA_ERROR(n, SemaSyntaxError, "'yield' inside generator expression");
        return false;
    case CodeBlock::Function: break;
    }
    return true;
}

// `def gen() -> T` yields values of type T
void SemanticAnalyser::check_yielded(ExprNode* value, TypeExpr* value_t) {
    if (function_types.empty() || value_t == nullptr) {
        return;
    }
    Arrow* fun_t = function_types[function_types.size() - 1];
    if (fun_t != nullptr && fun_t->returns != nullptr) {
        typecheck(value, value_t, nullptr, fun_t->returns, LOC);
    }
}

// `yield` / `yield from` in an annotation of a function body: the annotation is not evaluated
// there, but python's compiler still sees it and makes the function a generator
// (`def g(): x: (yield)` is a generator function). The value is not checked: it is never
// yielded
bool SemanticAnalyser::annotation_makes_generator(ExprNode* annotation) {
    struct Find: comptime::Walk {
        bool found = false;
        void expr(ExprNode*& slot) override {
            if (found || slot == nullptr) {
                return;
            }
            if (slot->kind == NodeKind::Yield || slot->kind == NodeKind::YieldFrom) {
                found = true;
                return;
            }
            children(slot);
        }
    } find;
    ExprNode* slot = annotation;
    find.expr(slot);
    if (!find.found || !check_yield_block(annotation)) {
        return false;
    }
    get_context().yield = true;
    return true;
}

TypeExpr* SemanticAnalyser::yield(Yield* n, int depth) {
    if (check_yield_block(n)) {
        get_context().yield = true;
    }

    auto r = exec<TypeExpr*>(n->value, depth);
    if (r.has_value()) {
        check_yielded(n->value.value(), r.value());
    }

    // the value sent to the generator, unknown
    return nullptr;
}
TypeExpr* SemanticAnalyser::yieldfrom(YieldFrom* n, int depth) {
    if (check_yield_block(n)) {
        if (current_block() != nullptr && current_block()->async) {
            SEMA_ERROR(n, SemaSyntaxError, "'yield from' inside async function");
        }
        get_context().yield = true;
    }

    // the elements of the iterable are yielded
    check_yielded(n->value, element_type(exec(n->value, depth)));

    // the return value of the sub generator, unknown
    return nullptr;
}

//  def fun(a: int, b:int) -> float:
//      pass
//
// Arrow1: (int, int) -> float
//
// Arrow2: (typeof(arg1), typeof(arg2)) -> ..
//
// <fun>(arg1 arg2 ...)
//

BindingEntry const* SemanticAnalyser::lookup(Name_t* n) {
    if (n == nullptr) {
        return nullptr;
    }

    if (auto* found = bindings.find(n->id)) {
        //
        // n->ctx = ExprContext::Load;
        // (not the names of builtins.pyi: shared by the analyses running in other threads)
        if (!n->shared) {
            n->store_id = found->store_id;
            n->load_id  = len(bindings.bindings);
        }


#if KW_SANITY_CHECK
        int idx = int (bindings.bindings.size()) - (n->load_id - n->store_id);
        if (idx < 0 || idx >= bindings.bindings.size()) {
            kwerror(outlog(), "Bad index got {} = (size: {}) - 1 - (load: {} store: {})", 
                idx, bindings.bindings.size(), n->load_id, n->store_id
            );
        }
        else {
            BindingEntry const* bndng = &bindings.bindings[idx];
            if (bndng != found) {
                kwerror(outlog(), "Expected to find {} but found {}", found->name, bndng->name);
            }
        }
#endif
        return found;
    }
    return nullptr;
}

Node* SemanticAnalyser::load_name(Name_t* n) {
    BindingEntry const* entry = lookup(n);
    if (entry) {
        return entry->value;
    }
    // a module name bound later (a function or a class defined below): the forward binding gives
    // its definition, its type is not known yet (the body is analysed at the end). Only from a
    // function or a method: at module level a name used before its definition is a NameError
    if (!function_scopes.empty()) {
        if (BindingEntry const* forward = bindings.forward(n->id)) {
            return forward->value;
        }
    }
    if (!function_scopes.empty() && is_module_name(n->id)) {
        return nullptr;
    }
    if (unknown_name_is_error(n)) {
        SEMA_ERROR(n, NameError, n, n->id);
        // the name is not resolved: the type of its value is unknown, its uses are not reported
        // again (the errors do not cascade)
        mark_unresolved(n);
    }
    return nullptr;
#if 0
    if (n == nullptr) {
        return nullptr;
    }


    Node* result = nullptr;
    int   varid  = 0;

    if (n->dynamic) {
        // Local variables | Arguments
        lyassert(n->offset != -1, "Reference should have a reverse lookup offset");
        varid  = int(bindings.bindings.size()) - n->offset;
        result = bindings.get_value(varid);
    } else {
        // Global variables
        result = bindings.get_value(n->varid);
    }

    return result;
#endif
}

// The class a name refers to, without reporting an error when it is not one
ClassDef* SemanticAnalyser::find_class(ExprNode* ref) {
    // Box[int]: the type of the instances of a generic class of the program is its subscript,
    // the class is the one of its value
    if (ref != nullptr && ref->kind == NodeKind::Subscript) {
        ref = cast<Subscript>(ref)->value;
    }
    Name* name = cast<Name>(ref);
    if (name == nullptr) {
        return nullptr;
    }
    BindingEntry const* entry = bindings.find(name->id);
    if (entry == nullptr && !function_scopes.empty()) {
        // a module name bound later (a class defined below): its definition is known, but only
        // from a function or a method (at module level a name used before its class is unknown)
        entry = bindings.forward(name->id);
    }
    return entry != nullptr ? cast<ClassDef>(entry->value) : nullptr;
}

static bool is_integer_type_name(String const& id) {
    static const char* const names[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "bool", "int"};
    for (const char* n: names) {
        if (id == n) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyser::compatible(TypeExpr* expected, TypeExpr* actual, int depth) {
    if (equal(expected, actual)) {
        return true;
    }
    if (expected == nullptr || actual == nullptr || depth > 64) {
        return false;
    }

    // unions: every member of the value is one of the expected types
    if (is_union(actual)) {
        Array<TypeExpr*> members;
        union_members(actual, members);
        for (TypeExpr* member: members) {
            if (!compatible(expected, member, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    if (is_union(expected)) {
        Array<TypeExpr*> members;
        union_members(expected, members);
        for (TypeExpr* member: members) {
            if (compatible(member, actual, depth + 1)) {
                return true;
            }
        }
        return false;
    }

    // class S(str): an S is a str
    if (ClassDef* actual_cls = find_class(actual)) {
        if (find_class(expected) == nullptr) {
            TypeExpr* base = builtin_base(actual_cls);
            if (base != nullptr && compatible(expected, base, depth + 1)) {
                return true;
            }
        }
    }

    // a type variable (PEP 695): its content is bound at the call, any value can be one
    if (expected->kind == NodeKind::TypeVarType || actual->kind == NodeKind::TypeVarType) {
        return true;
    }
    // Box[int]: the arguments of a generic class of the program are not checked (`Box(1)` is a
    // `Box`), its class is (a protocol of builtins.pyi keeps its arguments)
    auto erase = [&](TypeExpr* type) -> TypeExpr* {
        Subscript* sub = cast<Subscript>(type);
        return sub != nullptr && protocol_name(type).empty() ? sub->value : type;
    };
    if (erase(expected) != expected || erase(actual) != actual) {
        return compatible(erase(expected), erase(actual), depth + 1);
    }

    Name* expected_name = cast<Name>(expected);
    Name* actual_name   = cast<Name>(actual);

    if (stub_mode && ((expected_name != nullptr && str(expected_name->id) == "Any") ||
                      (actual_name != nullptr && str(actual_name->id) == "Any"))) {
        return true;
    }

    // every value is an object
    if (expected_name != nullptr && str(expected_name->id) == "object" && builtin_object != nullptr &&
        find_class(expected) == builtin_object) {
        return true;
    }

    if (expected_name != nullptr && actual_name != nullptr) {
        String e = str(expected_name->id);
        String a = str(actual_name->id);
        // int is python's integer: the fixed width integers convert to it and back,
        // bool is an integer
        if (is_integer_type_name(e) && is_integer_type_name(a) && (e == "int" || a == "int" || a == "bool")) {
            return true;
        }
        // an integer can be used where a float is expected, a number where a complex is
        if ((e == "f32" || e == "f64") && is_integer_type_name(a)) {
            return true;
        }
        if (e == "complex" && (is_integer_type_name(a) || a == "f32" || a == "f64")) {
            return true;
        }
        // an instance of a subclass can be used where its base class is expected
        return is_subclass(find_class(actual), find_class(expected));
    }

    // the containers: unknown elements are not checked
    auto elements = [&](TypeExpr* e, TypeExpr* a) {
        return e == nullptr || a == nullptr || compatible(e, a, depth + 1);
    };
    if (expected->kind == actual->kind) {
        switch (expected->kind) {
        case NodeKind::ArrayType:
            return elements(cast<ArrayType>(expected)->value, cast<ArrayType>(actual)->value);
        case NodeKind::SetType:
            return elements(cast<SetType>(expected)->value, cast<SetType>(actual)->value);
        case NodeKind::DictType:
            return elements(cast<DictType>(expected)->key, cast<DictType>(actual)->key) &&
                   elements(cast<DictType>(expected)->value, cast<DictType>(actual)->value);
        case NodeKind::TupleType: {
            TupleType* e = cast<TupleType>(expected);
            TupleType* a = cast<TupleType>(actual);
            // tuple[T, ...]: a tuple of any length whose elements are all T
            if (e->variadic && !e->types.empty()) {
                return elements(e->types[0], a->variadic && !a->types.empty() ? element_type(a) : nullptr);
            }
            if (a->variadic && !a->types.empty()) {
                // a tuple of any length: every element is a T
                return elements(nullptr, a->types[0]);
            }
            if (e->types.size() != a->types.size()) {
                return false;
            }
            for (std::size_t i = 0; i < e->types.size(); i++) {
                if (!elements(e->types[i], a->types[i])) {
                    return false;
                }
            }
            return true;
        }
        default: break;
        }
    }

    // a function type: the arguments are checked one by one, the keyword only and the
    // defaulted ones of the value are not required by the call the type describes
    Arrow* exp_arrow = cast<Arrow>(expected);
    Arrow* act_arrow = cast<Arrow>(actual);
    if (exp_arrow != nullptr && act_arrow != nullptr) {
        if (exp_arrow->variadic) {
            return compatible(exp_arrow->returns, act_arrow->returns, depth + 1);
        }
        auto kwonly = [](Arrow* a, int i) {
            return i < int(a->kwonly.size()) && a->kwonly[i];
        };
        auto defaulted = [](Arrow* a, int i) {
            return i < int(a->names.size()) && a->defaults.count(a->names[i]) > 0;
        };
        // a required keyword only argument of the value: a call the type describes gives its
        // arguments by position, so such a value is not one of them
        for (std::size_t i = 0; i < act_arrow->args.size(); i++) {
            if (kwonly(act_arrow, int(i)) && !defaulted(act_arrow, int(i))) {
                return false;
            }
        }
        // the arguments the value requires: the ones without a default, given by position
        // (a keyword only argument is given by name, a defaulted one is optional)
        int required = int(act_arrow->args.size());
        for (int i = 0; i < required; i++) {
            if (kwonly(act_arrow, i) || defaulted(act_arrow, i)) {
                required = i;
                break;
            }
        }
        if (int(exp_arrow->args.size()) != required) {
            return false;
        }
        // unknown types (unannotated arguments) are not checked
        auto check = [&](TypeExpr* e, TypeExpr* a) {
            return e == nullptr || a == nullptr || compatible(e, a, depth + 1);
        };
        for (std::size_t i = 0; i < exp_arrow->args.size(); i++) {
            if (!check(exp_arrow->args[i], act_arrow->args[i])) {
                return false;
            }
        }
        return check(exp_arrow->returns, act_arrow->returns);
    }
    return false;
}

// C3 linearization: the class, then its bases in an order that keeps every local order
// https://www.python.org/download/releases/2.3/mro/
bool SemanticAnalyser::class_mro(ClassDef* cls, Array<ClassDef*>& out, int depth) {
    out.clear();
    out.push_back(cls);
    if (depth > 64) {
        return false;
    }

    Array<Array<ClassDef*>> sequences;
    Array<ClassDef*>        bases;
    for (ExprNode* expr: cls->bases) {
        ClassDef* base = find_class(expr);
        if (base == nullptr || base == cls) {
            continue;
        }
        Array<ClassDef*> base_mro;
        if (!class_mro(base, base_mro, depth + 1)) {
            return false;
        }
        sequences.push_back(base_mro);
        bases.push_back(base);
    }
    sequences.push_back(bases);

    while (true) {
        // drop the empty sequences
        Array<Array<ClassDef*>> remaining;
        for (auto& seq: sequences) {
            if (!seq.empty()) {
                remaining.push_back(seq);
            }
        }
        sequences = remaining;
        if (sequences.empty()) {
            return true;
        }

        // the first head that is not in the tail of another sequence
        ClassDef* next = nullptr;
        for (auto& seq: sequences) {
            ClassDef* head    = seq[0];
            bool      in_tail = false;
            for (auto& other: sequences) {
                for (std::size_t i = 1; i < other.size(); i++) {
                    in_tail = in_tail || other[i] == head;
                }
            }
            if (!in_tail) {
                next = head;
                break;
            }
        }
        if (next == nullptr) {
            return false;
        }

        out.push_back(next);
        for (auto& seq: sequences) {
            if (!seq.empty() && seq[0] == next) {
                seq.erase(seq.begin());
            }
        }
    }
}

bool SemanticAnalyser::is_subclass(ClassDef* derived, ClassDef* base, int depth) {
    if (derived == nullptr || base == nullptr || depth > 64) {
        return false;
    }
    if (derived == base) {
        return true;
    }
    for (ExprNode* expr: derived->bases) {
        if (is_subclass(find_class(expr), base, depth + 1)) {
            return true;
        }
    }
    return false;
}

// the class of an instance type (no error: a type sema does not know was reported where it
// was found)
ClassDef* SemanticAnalyser::get_class(ExprNode* classref, int depth) { return find_class(classref); }

Arrow* SemanticAnalyser::build_constructor_type(ExprNode* fun, ClassDef* cls, int depth) {
    static StringRef __init_name("__init__");
    static StringRef __new_name("__new__");

    // Find __new__ and __init__, they can be inherited
    FunctionDef* __new  = nullptr;
    FunctionDef* __init = nullptr;

    int init_id = cls->get_attribute(__init_name);
    if (init_id != -1) {
        __init = cast<FunctionDef>(cls->attributes[init_id].stmt);
    }
    int new_id = cls->get_attribute(__new_name);
    if (new_id != -1) {
        __new = cast<FunctionDef>(cls->attributes[new_id].stmt);
    }

    kwdebug(semalog, "__init__ {} __new__ {}", (__init) != nullptr, __new != nullptr);

    //
    // Build the constructor type
    //
    int __new_arg_count  = __new ? int(__new->type->args.size()) : 0;
    int __init_arg_count = __init ? int(__init->type->args.size()) : 0;

    // The constructor type is cached on the class, it must not reference
    // the call site (`fun`) which can be freed before the class is
    Arrow* ctor_t   = cls->new_object<Arrow>();
    ctor_t->returns = make_ref(ctor_t, cls->name, Type_t());

    for (int i = 0; i < std::max(__new_arg_count, __init_arg_count); i++) {
        TypeExpr* _narg_t = __new && i < __new_arg_count ? (__new->type->args[i]) : nullptr;
        TypeExpr* _iarg_t = __init && i < __init_arg_count ? (__init->type->args[i]) : nullptr;

        if (i == 0) {
            if (_narg_t) {
                // new takes a type as first argument
                typecheck(nullptr, _narg_t, nullptr, Type_t(), LOC);
            }
            if (_iarg_t) {
                // init takes an object as first argument
                typecheck(nullptr,
                          _iarg_t,
                          nullptr,
                          fun,
                          LOC);  // fun should be a Name that points to the class
            }
            continue;
        } else {
            if (_iarg_t && _narg_t) {
                // we expect __new__ and __init__ arg to match
                typecheck(nullptr, _narg_t, nullptr, _iarg_t, LOC);
            }

            TypeExpr* arg_t = _iarg_t ? _iarg_t : _narg_t;
            ctor_t->args.push_back(arg_t);
        }
    }

    // A class of builtins.pyi or of an imported module is shared by every analysis of the process
    // (GCObject::shared): its constructor type is made under the module being analysed
    // (GCObject::shared_owner), caching it on the class would leave that type pointing into the
    // AST of the module that read the class last (see ClassDef::ctor_t). Only the classes of the
    // module sema analyses cache their type: it is made under the class, the cache points into the
    // AST that owns it. A generic class does not cache either: the type of its instances depends on
    // the arguments of the call, the arrow is made per call site (see SemanticAnalyser::class_call)
    if (!cls->shared && cls->type_params.empty()) {
        cls->ctor_t = ctor_t;
    }
    kwdebug(semalog, "Built constructor type {}", str(ctor_t));
    return ctor_t;
}

Arrow*
SemanticAnalyser::get_arrow(ExprNode* fun, ExprNode* type, int depth, int& offset, ClassDef*& cls) {

    if (type == nullptr) {
        return nullptr;
    }

    switch (type->kind) {
    case NodeKind::Arrow: {
        offset = 0;
        return cast<Arrow>(type);
    }
    case NodeKind::BuiltinType: {
        if (!equal(type, Type_t())) {
            return nullptr;
        }

        // Fetch the class type inside the binding
        cls = get_class(fun, depth);

        if (cls == nullptr) {
            kwwarn(semalog, "Could not resolve class");
            return nullptr;
        }
        TypeExpr* arrow = nullptr;

        // a generic class builds its constructor type per call site (its instances are typed by
        // the arguments, see SemanticAnalyser::class_call): the arrow is made under the class and
        // not cached on it
        if (cls->ctor_t != nullptr) {
            return cls->ctor_t;
        }
        return build_constructor_type(fun, cls, depth);
    }
    default: break;
    }
    return nullptr;
}

bool SemanticAnalyser::reorder_arguments(Call* call, FunctionDef* def) {
    // return;
    // Transform as many argument as possible to positional
    //
    //  We should probably only allow *args && **kwargs at compile time
    //  as code generator helper
    //
    Array<Keyword>   args;
    Array<ExprNode*> final_args;
    Array<ExprNode*> var_args;
    Array<Keyword>   kw_args;

    Array<int> used_keywords;

    if (def->native) {
        // detected native function
        // native function do not have named arguments
        // so we cannot reorder
        if (call->keywords.size() > 0) {
            SEMA_ERROR(
                    call,
                    TypeError, 
                    fmt::format(
                        "TypeError: Native function only support positional arguments"
                    )
                );
            return false;
        }
        return true;
    }

    int i = 0;

    def->args.visit([&](ArgumentIter<false> const & arg) {
        Keyword kw;

        if (in(arg.kind, ArgumentKind::PosOnly, ArgumentKind::Regular)) {
            ExprNode* arg_value = arg.value;

            if (i < call->args.size()) {
                arg_value = call->args[i];
            }

            if (in(arg.kind, ArgumentKind::Regular)) {
                // Regular argument defined with a keyword
                for(int k = 0; k < call->keywords.size(); k++) {
                    if (arg.arg.arg == call->keywords[k].arg) {
                        arg_value = call->keywords[k].value;
                        used_keywords.push_back(k);
                        break;
                    }
                }
            }

            kw.arg = arg.arg.arg;
            kw.value = arg_value;
            args.push_back(kw);
            i += 1;
            return;
        }

        // push remaining args as variadic args
        // we probably want to save those in a different array
        if (in(arg.kind, ArgumentKind::VarArg)) {
            for(int k = i; k < call->args.size(); k++) {
                var_args.push_back(call->args[k]);
            }
            return;
        }

        if (in(arg.kind, ArgumentKind::KwOnly)) {
            ExprNode* arg_value = arg.value;
            
            for(int k = 0; k < call->keywords.size(); k++) {
                // The argument is defined in the call
                if (call->keywords[k].arg == arg.arg.arg) {
                    arg_value = call->keywords[k].value;
                    used_keywords.push_back(k);
                    break;
                }
            }

            kw.arg = arg.arg.arg;
            kw.value = arg_value;
            args.push_back(kw);
            return;
        }

        // Final kw arguments, that do not match anything
        if (in(arg.kind, ArgumentKind::KwArg)) {
            for(int k = 0; k < call->keywords.size(); k++) {
                if (!contains(used_keywords, k)) {
                    kw_args.push_back(kw);
                }
            }
        }
    });

    bool is_ok = true;
    final_args.reserve(args.size());
    for(Keyword kw: args) {
        if (kw.value == nullptr) {
            is_ok = false;
            SEMA_ERROR(call,
                       TypeError,
                       fmt::format("TypeError: {} missing 1 required positional argument: '{}'",
                                   str(call),
                                   str(kw.arg)),
                       "E-type-arity");
        }
        final_args.push_back(kw.value);
    }

    // args - reordered (include posonly, regular & kwonly)
    // varargs list of args
    // kwargs dictionnary   
    call->args = final_args;
    call->varargs = var_args;
    call->keywords = kw_args;
    return is_ok;
}

static bool is_type_named(TypeExpr* type, std::initializer_list<const char*> names) {
    Name* name = cast<Name>(type);
    if (name == nullptr) {
        return false;
    }
    String id = str(name->id);
    for (const char* n: names) {
        if (id == n) {
            return true;
        }
    }
    return false;
}

static bool is_integer_type(TypeExpr* type) {
    return is_type_named(type, {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "bool"});
}

static bool is_number_type(TypeExpr* type) {
    return is_integer_type(type) || is_type_named(type, {"f32", "f64"});
}

TypeExpr* SemanticAnalyser::joinedstr(JoinedStr* n, int depth) {
    for (auto* value: n->values) {
        exec(value, depth);
    }
    return make_ref(n, "str", Type_t());
}

// TypeExpr* SemanticAnalyser::condjump(CondJump_t* n, int depth) {
//     return nullptr;
// }

TypeExpr* SemanticAnalyser::exported(Exported* n, int depth) {
    TypeExpr* return_type = nullptr;

    exported_stack.push_back(n);
    if (n->node && n->node->family() == NodeFamily::Expression) {
        return_type = exec(reinterpret_cast<ExprNode*>(n->node), depth);
    } else if (n->node && n->node->family() == NodeFamily::Statement) {
        return_type = exec(reinterpret_cast<StmtNode*>(n->node), depth);
    }

    exported_stack.pop_back();
    return return_type;
}

// The format spec of `{value:spec}` is checked against the type of the value, like
// format(value, spec) does for the builtin types.
// https://docs.python.org/3/library/string.html#formatspec
TypeExpr* SemanticAnalyser::formattedvalue(FormattedValue* n, int depth) {
    TypeExpr* vtype = exec(n->value, depth);

    // the replacement fields of a dynamic spec `{x:>{width}}`
    Constant* static_spec = nullptr;
    if (n->format_spec != nullptr) {
        for (auto* value: n->format_spec->values) {
            if (value->kind != NodeKind::Constant) {
                exec(value, depth);
            }
        }
        if (n->format_spec->values.size() == 1) {
            static_spec = cast<Constant>(n->format_spec->values[0]);
        }
    }

    // !r !s !a convert the value to a str first
    bool converted = n->conversion.has_value() && n->conversion.value() != ConversionKind::None;

    if (static_spec != nullptr && static_spec->value.is_type<String>() && vtype != nullptr) {
        String const& text = static_spec->value.as<String>();
        String        kind;

        if (converted) {
            kind = "str";
        } else if (Name* name = cast<Name>(vtype)) {
            String id = str(name->id);
            if (id == "i8" || id == "i16" || id == "i32" || id == "i64" || id == "u8" ||
                id == "u16" || id == "u32" || id == "u64" || id == "bool" || id == "int") {
                kind = "int";
            } else if (id == "f32" || id == "f64") {
                kind = "float";
            } else if (id == "str") {
                kind = "str";
            } else if (ClassDef* cls = find_class(vtype)) {
                // without __format__, object.__format__ only accepts an empty spec
                ClassDef*    owner  = nullptr;
                FunctionDef* format = nullptr;
                std::tie(owner, format) = find_method(vtype, "__format__", depth);
                // inherited from object (builtins.pyi)
                if (format != nullptr && builtin_object != nullptr) {
                    int id = builtin_object->get_attribute(StringRef("__format__"));
                    if (id != -1 && builtin_object->attributes[id].stmt == format) {
                        format = nullptr;
                    }
                }
                if (format == nullptr && !text.empty() && !open_class(cls)) {
                    SEMA_ERROR(n,
                               TypeError,
                               fmt::format("TypeError: unsupported format string passed to {}.__format__",
                                           str(cls->name)));
                }
            }
        }

        FormatSpecifier spec = FormatSpecifier::parse(text);
        String          error;

        if (kind.empty() || text.empty()) {
            // user type with __format__ or unknown type
        } else if (!spec.valid) {
            error = fmt::format("Invalid format specifier '{}' for object of type '{}'", text, kind);
        } else if (kind == "int") {
            if (spec.type != '\0' && !spec.is_integer() && !spec.is_float() && spec.type != 'n') {
                error = fmt::format("Unknown format code '{}' for object of type 'int'", spec.type);
            } else if (spec.has_precision && !spec.is_float()) {
                error = "Precision not allowed in integer format specifier";
            }
        } else if (kind == "float") {
            if (spec.type != '\0' && !spec.is_float() && spec.type != 'n') {
                error = fmt::format("Unknown format code '{}' for object of type 'float'", spec.type);
            }
        } else if (kind == "str") {
            if (spec.type != '\0' && spec.type != 's') {
                error = fmt::format("Unknown format code '{}' for object of type 'str'", spec.type);
            } else if (spec.sign != '\0') {
                error = "Sign not allowed in string format specifier";
            } else if (spec.alternate != '\0') {
                error = "Alternate form (#) not allowed in string format specifier";
            } else if (spec.align == '=') {
                error = "'=' alignment not allowed in string format specifier";
            } else if (spec.grouping != '\0') {
                error = fmt::format("Cannot specify '{}' with 's'.", spec.grouping);
            }
        }

        if (!error.empty()) {
            SEMA_ERROR(n, ValueError, std::string(error.c_str()));
        }
    }

    return make_ref(n, "str", Type_t());
}

TypeExpr* SemanticAnalyser::placeholder(Placeholder* n, int depth) { return nullptr; }
TypeExpr* SemanticAnalyser::constant(Constant* n, int depth) {
    switch (meta::ValueTypes(n->value.tag)) {
    case meta::ValueTypes::i8: return make_ref(n, "i8", Type_t());
    case meta::ValueTypes::i16: return make_ref(n, "i16", Type_t());
    case meta::ValueTypes::i32: return make_ref(n, "i32", Type_t());
    case meta::ValueTypes::i64: return make_ref(n, "i64", Type_t());

    case meta::ValueTypes::u8: return make_ref(n, "u8", Type_t());
    case meta::ValueTypes::u16: return make_ref(n, "u16", Type_t());
    case meta::ValueTypes::u32: return make_ref(n, "u32", Type_t());
    case meta::ValueTypes::u64: return make_ref(n, "u64", Type_t());

    case meta::ValueTypes::f32: return make_ref(n, "f32", Type_t());
    case meta::ValueTypes::f64: return make_ref(n, "f64", Type_t());
    case meta::ValueTypes::i1: return make_ref(n, "bool", Type_t());

    // case meta::ValueTypes::i8: return make_ref(n, "str", Type_t());
    default: break;
    }

    static int strid = meta::type_id<String>();
    if (n->value.tag == strid) {
        return make_ref(n, "str", Type_t());
    }

    // 2j, ..., b"", integer literals that do not fit in 64 bits
    if (n->value.is_type<Imaginary>()) {
        return make_ref(n, "complex", Type_t());
    }
    if (n->value.is_type<_Ellipsis>()) {
        return make_ref(n, "ellipsis", Type_t());
    }
    if (n->value.is_type<Bytes>()) {
        return make_ref(n, "bytes", Type_t());
    }
    if (n->value.is_type<BigInt>()) {
        return make_ref(n, "int", Type_t());
    }

    return nullptr;
}

// This is only called when loading
// Python name of a builtin container type, empty for the other types
static String container_name(TypeExpr* type) {
    if (type == nullptr) {
        return String();
    }
    switch (type->kind) {
    case NodeKind::ArrayType: return "list";
    case NodeKind::DictType: return "dict";
    case NodeKind::SetType: return "set";
    case NodeKind::TupleType: return "tuple";
    case NodeKind::Name: {
        String id = str(cast<Name>(type)->id);
        if (id == "str" || id == "bytes") {
            return id;
        }
        return String();
    }
    default: return String();
    }
}

static bool is_property(FunctionDef* fun) {
    for (Decorator const& deco: fun->decorator_list) {
        ExprNode* expr = deco.expr;
        if (Name* name = cast<Name>(expr)) {
            String id = str(name->id);
            if (id == "property" || id == "cached_property") {
                return true;
            }
        }
        // @x.setter, @functools.cached_property
        if (Attribute* attr = cast<Attribute>(expr)) {
            String id = str(attr->attr);
            if (id == "setter" || id == "getter" || id == "deleter" || id == "cached_property") {
                return true;
            }
        }
    }
    return false;
}

// the string of `"name"` (empty when the expression is not a string literal)
static String literal_string(ExprNode* expr) {
    if (Constant* cst = cast<Constant>(expr)) {
        if (cst->value.is_type<String>()) {
            return cst->value.as<String>();
        }
    }
    return String();
}

// the names a node binds (python's binding sites), an attribute store `o.x = v` included: they
// are the names `__debug__` cannot be, and the names `C.x = 1` must bind once to name the class
template <typename F>
static void bound_names(Node* node, F bind) {
    auto maybe  = [&](Optional<Identifier> const& name) {
        if (name.has_value()) {
            bind(name.value());
        }
    };
    auto params = [&](Array<TypeParam> const& type_params) {
        for (TypeParam const& param: type_params) {
            bind(param.name);
        }
    };
    auto keywords = [&](Array<Keyword> const& kws) {
        for (Keyword const& kw: kws) {
            bind(kw.arg);
        }
    };
    auto arguments = [&](Arguments& args) {
        args.visit([&](ArgumentIter<false> const& iter) { bind(iter.arg.arg); });
    };
    auto target = [&](ExprNode* expr, bool store_attribute = true) {
        Array<ExprNode*> targets{expr};
        while (!targets.empty()) {
            ExprNode* item = targets.back();
            targets.pop_back();
            if (Name* name = cast<Name>(item)) {
                bind(name->id);
            } else if (Attribute* attr = cast<Attribute>(item)) {
                if (store_attribute) {
                    bind(attr->attr);
                }
            } else if (Starred* star = cast<Starred>(item)) {
                targets.push_back(star->value);
            } else if (TupleExpr* tuple = cast<TupleExpr>(item)) {
                targets.insert(targets.end(), tuple->elts.begin(), tuple->elts.end());
            } else if (ListExpr* list = cast<ListExpr>(item)) {
                targets.insert(targets.end(), list->elts.begin(), list->elts.end());
            }
        }
    };
    auto generators = [&](Array<Comprehension> const& gens) {
        for (Comprehension const& gen: gens) {
            target(gen.target);
        }
    };

    switch (node->kind) {
    case NodeKind::Assign:
        for (ExprNode* t: cast<Assign>(node)->targets) {
            target(t);
        }
        break;
    case NodeKind::AugAssign: target(cast<AugAssign>(node)->target, false); break;
    case NodeKind::AnnAssign: target(cast<AnnAssign>(node)->target); break;
    case NodeKind::NamedExpr: target(cast<NamedExpr>(node)->target); break;
    case NodeKind::For: target(cast<For>(node)->target); break;
    case NodeKind::With:
        for (WithItem const& item: cast<With>(node)->items) {
            if (item.optional_vars.has_value()) {
                target(item.optional_vars.value());
            }
        }
        break;
    case NodeKind::Delete:
        for (ExprNode* t: cast<Delete>(node)->targets) {
            target(t, false);
        }
        break;
    case NodeKind::ListComp: generators(cast<ListComp>(node)->generators); break;
    case NodeKind::SetComp: generators(cast<SetComp>(node)->generators); break;
    case NodeKind::DictComp: generators(cast<DictComp>(node)->generators); break;
    case NodeKind::GeneratorExp: generators(cast<GeneratorExp>(node)->generators); break;
    case NodeKind::Lambda: arguments(cast<Lambda>(node)->args); break;
    case NodeKind::Call: keywords(cast<Call>(node)->keywords); break;
    case NodeKind::FunctionDef: {
        FunctionDef* def = cast<FunctionDef>(node);
        bind(def->name);
        params(def->type_params);
        arguments(def->args);
        break;
    }
    case NodeKind::ClassDef: {
        ClassDef* cls = cast<ClassDef>(node);
        bind(cls->name);
        params(cls->type_params);
        keywords(cls->keywords);
        break;
    }
    case NodeKind::TypeAlias:
        bind(cast<TypeAlias>(node)->name);
        params(cast<TypeAlias>(node)->type_params);
        break;
    case NodeKind::Import:
    case NodeKind::ImportFrom:
        for (Alias const& alias: node->kind == NodeKind::Import ? cast<Import>(node)->names
                                                                : cast<ImportFrom>(node)->names) {
            bind(alias.asname.has_value() ? alias.asname.value() : alias.name);
        }
        break;
    case NodeKind::Try:
        for (ExceptHandler const& handler: cast<Try>(node)->handlers) {
            maybe(handler.name);
        }
        break;
    case NodeKind::MatchMapping: maybe(cast<MatchMapping>(node)->rest); break;
    case NodeKind::MatchStar: maybe(cast<MatchStar>(node)->name); break;
    case NodeKind::MatchAs: maybe(cast<MatchAs>(node)->name); break;
    case NodeKind::MatchClass:
        for (Identifier const& name: cast<MatchClass>(node)->kwd_attrs) {
            bind(name);
        }
        break;
    default: break;
    }
}

// __debug__ is a constant: no statement nor expression can bind it (python's forbidden_name)
void SemanticAnalyser::check_debug_binding(Node* node, StringRef debug) {
    int bound = 0;
    bound_names(node, [&](StringRef name) { bound += name == debug; });
    if (bound > 0 && node->kind == NodeKind::Delete) {
        SEMA_ERROR(node, SemaSyntaxError, "cannot delete __debug__");
    } else if (bound > 0) {
        SEMA_ERROR(node, SemaSyntaxError, "cannot assign to __debug__");
    }
}


void SemanticAnalyser::collect_stored_attributes(Node* root, int) {
    StringRef const debug("__debug__");
    // an explicit stack: the nesting of a program is not bounded by the C++ stack
    Array<Node*> stack{root};
    // how many times the module binds each name, and the class or function binding it: `C` of
    // `C.x = 1` names the class only when the `class C:` statement is the one binding of `C` in
    // the module (a parameter, a local, a lambda, a walrus or a comprehension variable named `C`
    // may hold anything)
    Dict<StringRef, int>   bindings;
    Dict<StringRef, Node*> definitions;
    // the stores whose owner is a name (`C.x = 1`, `setattr(C, "x", 1)`), resolved after the walk
    Array<std::pair<StringRef, StringRef>> named_stores;
    // a store on a value sema cannot name keeps the module wide rule
    auto store = [&](ExprNode* owner, StringRef attr) {
        if (Name* name = cast<Name>(owner)) {
            named_stores.push_back({name->id, attr});
            return;
        }
        if (!contains(stored_attributes, attr)) {
            stored_attributes.push_back(attr);
        }
        String stored = str(attr);
        if (stored == "__defaults__" || stored == "__kwdefaults__" || stored == "__code__") {
            any_defaults_reassigned = true;
        }
    };
    while (!stack.empty()) {
        Node* node = stack.back();
        stack.pop_back();
        if (node == nullptr) {
            continue;
        }
        // builtins.pyi declares it
        if (!stub_mode) {
            check_debug_binding(node, debug);
        }
        bound_names(node, [&](StringRef name) { bindings[name] += 1; });
        // a decorated definition binds what the decorator returns: it is not the class (function)
        if (ClassDef* cls = cast<ClassDef>(node)) {
            stored_on_class[cls];  // every class of the module is a key: its subclasses are found
            if (cls->decorator_list.empty()) {
                definitions[cls->name] = node;
            }
        } else if (FunctionDef* fun = cast<FunctionDef>(node)) {
            if (fun->decorator_list.empty()) {
                definitions[fun->name] = node;
            }
        }
        // the targets of the assignments, deletions, loops and with statements
        Array<ExprNode*> targets;
        switch (node->kind) {
        case NodeKind::Assign: targets = cast<Assign>(node)->targets; break;
        case NodeKind::Delete: targets = cast<Delete>(node)->targets; break;
        case NodeKind::AugAssign: targets.push_back(cast<AugAssign>(node)->target); break;
        case NodeKind::AnnAssign: targets.push_back(cast<AnnAssign>(node)->target); break;
        case NodeKind::For: targets.push_back(cast<For>(node)->target); break;
        case NodeKind::With:
            for (WithItem const& item: cast<With>(node)->items) {
                if (item.optional_vars.has_value()) {
                    targets.push_back(item.optional_vars.value());
                }
            }
            break;
        default: break;
        }
        while (!targets.empty()) {
            ExprNode* target = targets.back();
            targets.pop_back();
            if (target == nullptr) {
                continue;
            }
            if (TupleExpr* tuple = cast<TupleExpr>(target)) {
                for (ExprNode* elt: tuple->elts) {
                    targets.push_back(elt);
                }
            } else if (ListExpr* list = cast<ListExpr>(target)) {
                for (ExprNode* elt: list->elts) {
                    targets.push_back(elt);
                }
            } else if (Starred* star = cast<Starred>(target)) {
                targets.push_back(star->value);
            } else if (Attribute* attr = cast<Attribute>(target)) {
                store(attr->value, attr->attr);
                // builtins.x = v: every module sees x
                if (Name* owner = cast<Name>(attr->value)) {
                    if (str(owner->id) == "builtins" || str(owner->id) == "__builtins__") {
                        dynamic_names = true;
                        // builtins.__import__ = hook: an import statement binds anything
                        if (str(attr->attr) == "__import__") {
                            dynamic_imports = true;
                        }
                    }
                }
                // a hook added to a class later (`C.__getattr__ = f`) opens every class
                String name = str(attr->attr);
                if (name == "__getattr__" || name == "__getattribute__" || name == "__class__") {
                    dynamic_attributes = true;
                }
            }
        }

        if (Attribute* attr = cast<Attribute>(node)) {
            // the attribute dict of an object can be changed through any alias
            String name = str(attr->attr);
            if (name == "__dict__") {
                dynamic_attributes = true;
            }
            if (Name* owner = cast<Name>(attr->value)) {
                if (str(owner->id) == "sys" &&
                    (name == "modules" || name == "meta_path" || name == "path_hooks" || name == "path")) {
                    dynamic_imports = true;
                }
            }
        } else if (Call* call = cast<Call>(node)) {
            // setattr(obj, "x", v), delattr(obj, "x"), object.__setattr__(obj, "x", v)
            String func;
            if (Name* name = cast<Name>(call->func)) {
                func = str(name->id);
            } else if (Attribute* attr = cast<Attribute>(call->func)) {
                func = str(attr->attr);
            }
            // the lowering writes obj.x as __builtin_getattr(obj, "x") (and setattr / delattr)
            if (func == "__builtin_getattr" && call->args.size() == 2) {
                String name = literal_string(call->args[1]);
                if (name == "__dict__") {
                    dynamic_attributes = true;
                }
                if (Name* owner = cast<Name>(call->args[0])) {
                    if (str(owner->id) == "sys" && (name == "modules" || name == "meta_path" ||
                                                    name == "path_hooks" || name == "path")) {
                        dynamic_imports = true;
                    }
                }
            }
            if (func == "__builtin_setattr" || func == "__builtin_delattr") {
                if (call->args.size() >= 2) {
                    String name = literal_string(call->args[1]);
                    if (Name* owner = cast<Name>(call->args[0])) {
                        if (str(owner->id) == "builtins" || str(owner->id) == "__builtins__") {
                            dynamic_names = true;
                            if (name == "__import__") {
                                dynamic_imports = true;
                            }
                        }
                    }
                    if (name == "__getattr__" || name == "__getattribute__" || name == "__class__") {
                        dynamic_attributes = true;
                    }
                }
            }
            if (func == "setattr" || func == "delattr" || func == "__setattr__" || func == "__delattr__" ||
                func == "__builtin_setattr" || func == "__builtin_delattr") {
                bool named = false;
                for (std::size_t i = 0; i < call->args.size(); i++) {
                    String lit = literal_string(call->args[i]);
                    if (!lit.empty()) {
                        // setattr(C, "x", v) stores on C; `o.__setattr__("x", v)` on an unknown o
                        bool owned = i == 1 && cast<Name>(call->func) != nullptr;
                        store(owned ? call->args[0] : nullptr, StringRef(lit));
                        named = true;
                    }
                }
                if (!named) {
                    dynamic_attributes = true;
                }
            } else if (func == "vars" && !call->args.empty()) {
                dynamic_attributes = true;
            } else if (func == "vars" || func == "globals" || func == "exec") {
                dynamic_names = true;
            }
            // the lazily evaluated value of a type alias, bound of a type parameter
            if (func == "__builtin_typealias" || func == "__builtin_typeparam") {
                for (std::size_t i = 1; i < call->args.size(); i++) {
                    if (Name* name = cast<Name>(call->args[i])) {
                        lazy_functions.push_back(name->id);
                    }
                }
            }
            // exec(code, ns), eval(code, ns, locals): the namespaces get any value
            if (func == "exec" || func == "eval") {
                for (std::size_t i = 1; i < call->args.size(); i++) {
                    if (Name* name = cast<Name>(call->args[i])) {
                        namespace_dicts.push_back(name->id);
                    }
                }
            }
        }
        for (GCObject* child: node->get_children()) {
            if (Node* sub = dynamic_cast<Node*>(child)) {
                stack.push_back(sub);
            }
        }
    }
    // `from m import *` and exec / globals() can rebind any name
    bool rebound = dynamic_names || bindings.find(StringRef("*")) != bindings.end();
    for (auto const& [owner, attr]: named_stores) {
        Node* def = rebound || bindings[owner] != 1 ? nullptr : definitions[owner];
        if (ClassDef* cls = cast<ClassDef>(def)) {
            // the attribute exists on that class and on its subclasses
            Array<StringRef>& names = stored_on_class[cls];
            if (!contains(names, attr)) {
                names.push_back(attr);
            }
            continue;
        }
        if (!contains(stored_attributes, attr)) {
            stored_attributes.push_back(attr);
        }
        // f.__defaults__ = (), f.__kwdefaults__ = {...}, f.__code__ = ...: only f is relaxed
        String stored = str(attr);
        if (stored == "__defaults__" || stored == "__kwdefaults__" || stored == "__code__") {
            if (FunctionDef* fun = cast<FunctionDef>(def)) {
                reassigned_defaults[fun] = true;
            } else {
                any_defaults_reassigned = true;
            }
        }
    }
}

bool SemanticAnalyser::unknown_name_is_error(ExprNode*) {
    if (dynamic_names || lazy_values > 0) {
        return false;
    }
    // a class body with a metaclass: __prepare__ can give the body a namespace of its own
    for (int i = int(code_blocks.size()) - 1; i >= 0; i--) {
        CodeBlock const& block = code_blocks[i];
        if (block.kind == CodeBlock::Class) {
            ClassDef* cls = cast<ClassDef>(block.node);
            if (cls != nullptr) {
                for (Keyword const& kw: cls->keywords) {
                    if (str(kw.arg) == "metaclass") {
                        return false;
                    }
                }
            }
        }
        if (block.kind == CodeBlock::Function) {
            FunctionDef* fun = cast<FunctionDef>(block.node);
            if (fun != nullptr && contains(lazy_functions, fun->name)) {
                return false;
            }
        }
        if (block.kind != CodeBlock::Comprehension && block.kind != CodeBlock::GeneratorExp) {
            break;
        }
    }
    return true;
}

bool SemanticAnalyser::builtin_exception(ClassDef* cls, int depth) {
    if (cls == nullptr || depth > 32 || builtin_stub().regular_class(cls) == nullptr) {
        return false;
    }
    if (str(cls->name) == "BaseException") {
        return true;
    }
    for (ExprNode* base: cls->bases) {
        if (builtin_exception(find_class(base), depth + 1)) {
            return true;
        }
    }
    return false;
}

// The attributes of a native class: the members of its C++ metadata (meta::ReflectionTrait::
// register_members, the members the native module builder registered for its methods). sema reads
// them instead of the attribute tables of the class (the builder owns that module, sema does not
// write into a class of an imported one): the type is the sema name of the C++ type of the member.
// Returns the type of the member, nullptr when sema does not know it (a user struct, ...): the
// attribute is then of unknown type, not an error.
TypeExpr* SemanticAnalyser::native_attribute(Attribute* n, ClassDef* class_t) {
    meta::Property const& prop = meta::member(class_t->type_id, std::string(str(n->attr)));
    if (prop.name.empty()) {
        return nullptr;
    }

    // a method of the class (`.def<&T::m>` of the builder registers it): the type of the attribute
    // is the arrow of the FunctionDef the builder put in the class, not the type of the member.
    // The attribute stays resolved on that FunctionDef: the tree evaluator calls a native method
    // through it (TreeEvaluator::attribute)
    int attrid = class_t->get_attribute(n->attr);
    if (attrid != -1 && prop.callable) {
        return nullptr;
    }

    n->attrid   = attrid;
    n->resolved = nullptr;

    switch (meta::ValueTypes(prop.type)) {
    case meta::ValueTypes::i8: return make_ref(n, "i8", Type_t());
    case meta::ValueTypes::i16: return make_ref(n, "i16", Type_t());
    case meta::ValueTypes::i32: return make_ref(n, "i32", Type_t());
    case meta::ValueTypes::i64: return make_ref(n, "i64", Type_t());
    case meta::ValueTypes::u8: return make_ref(n, "u8", Type_t());
    case meta::ValueTypes::u16: return make_ref(n, "u16", Type_t());
    case meta::ValueTypes::u32: return make_ref(n, "u32", Type_t());
    case meta::ValueTypes::u64: return make_ref(n, "u64", Type_t());
    case meta::ValueTypes::f32: return make_ref(n, "f32", Type_t());
    case meta::ValueTypes::f64: return make_ref(n, "f64", Type_t());
    case meta::ValueTypes::i1: return make_ref(n, "bool", Type_t());
    default: break;
    }

    // the members are read by name at runtime (the tree evaluator, meta::getattr): the type of a
    // member of another type is unknown rather than a name sema would have to resolve
    kwdebug(semalog, "native attribute {} of {} has an unknown type", str(n->attr), str(class_t->name));
    return nullptr;
}

// True when `n` is an attribute of a native class that is a member of its metadata (a data member:
// a method keeps the arrow of the FunctionDef the builder put in the class)
bool SemanticAnalyser::native_member(Attribute* n, ClassDef* class_t) {
    meta::Property const& prop = meta::member(class_t->type_id, std::string(str(n->attr)));
    return !prop.name.empty() && !prop.callable;
}

bool SemanticAnalyser::attribute_may_exist(ClassDef* cls, StringRef name) {
    // __annotations__: an instance reads the one of the first class of its mro that has
    // annotations (python creates it for the annotated classes)
    if (str(name) == "__annotations__") {
        return true;
    }
    if (dynamic_attributes) {
        return true;
    }
    // the module stores the attribute on a value whose class sema cannot name (`it.x = 1`,
    // `setattr(it, "x", 1)`): the attribute may exist on any object of the module
    if (contains(stored_attributes, name)) {
        return true;
    }
    // the class is known: the attribute exists when it is stored on a class related to `cls` by
    // inheritance. A value typed `cls` may be an instance of any subclass of it, so the classes
    // looked at are the ones that have `cls` among their ancestors, and the stores on their
    // ancestors (`cls` and its bases included) count
    if (cls == nullptr) {
        return false;
    }
    bool stored = false;
    for (auto const& [stored_cls, names]: stored_on_class) {
        stored = stored || contains(names, name);
    }
    if (!stored) {
        return false;
    }
    // the ancestors of a class, itself included; `unknown`: a base sema cannot name, the class
    // may then derive from anything
    auto ancestors = [&](ClassDef* sub, bool& unknown) {
        Array<ClassDef*> todo{sub};
        for (std::size_t i = 0; i < todo.size() && i < 64; i++) {
            for (ExprNode* base: todo[i]->bases) {
                ClassDef* base_cls = find_class(base);
                unknown            = unknown || base_cls == nullptr;
                if (base_cls != nullptr && !contains(todo, base_cls)) {
                    todo.push_back(base_cls);
                }
            }
        }
        return todo;
    };
    Array<ClassDef*> candidates{cls};
    for (auto const& [sub, names]: stored_on_class) {
        candidates.push_back(sub);
    }
    for (ClassDef* sub: candidates) {
        bool             unknown = false;
        Array<ClassDef*> line    = ancestors(sub, unknown);
        if (!unknown && !contains(line, cls)) {
            continue;
        }
        for (ClassDef* ancestor: line) {
            auto found = stored_on_class.find(ancestor);
            if (found != stored_on_class.end() && contains(found->second, name)) {
                return true;
            }
        }
    }
    return false;
}

bool SemanticAnalyser::defaults_reassigned(FunctionDef* def) const {
    // the module changes the defaults of a function it does not name: every user function of the
    // module might have new defaults
    if (any_defaults_reassigned) {
        return true;
    }
    if (def == nullptr) {
        return false;
    }
    auto found = reassigned_defaults.find(def);
    return found != reassigned_defaults.end();
}

TypeExpr* SemanticAnalyser::attribute(Attribute* n, int depth) {
    // <value>.<name>
    auto* type_t = exec(n->value, depth);

    // the builtin types: [].append, "".split, (1).bit_length, ... (builtins.pyi)
    String kind = stub_type_name(type_t);
    if (!kind.empty()) {
        BuiltinStub const& stub = builtin_stub();
        StubClass const*   cls  = stub.find_class(kind);
        String             attr = str(n->attr);
        if (Overloads const* methods = stub.find_method(kind, attr)) {
            container_receivers[n] = type_t;
            return bound_method_arrow((*methods)[0], receiver_params(type_t, cls), n);
        }
        TypeExpr* attr_t = nullptr;
        if (stub.find_attribute(kind, attr, attr_t)) {
            return substitute(attr_t, receiver_params(type_t, cls), n);
        }
        // the iterators (generators, ...) have more methods than the protocol says
        if (cls != nullptr && !cls->protocol) {
            SEMA_ERROR(n,
                       AttributeError,
                       std::string(fmt::format("AttributeError: '{}' object has no attribute '{}'",
                                               kind,
                                               attr)
                                       .c_str()));
        }
        return nullptr;
    }

    auto* class_t = find_class(type_t);

    if (class_t == nullptr) {
        // an unknown type, a module, a class object: the attribute is not checked
        // (the lookup of the value reported its own errors)
        return nullptr;
    }

    // a name sema could not resolve: the attribute is not reported again (the NameError is the
    // only error of the expression)
    if (is_unresolved_type(type_t)) {
        return nullptr;
    }

    // super(): the attributes of the next class of the mro (not modeled), not of super itself
    if (StubClass const* stub_cls = builtin_stub().regular_class(class_t)) {
        if (stub_cls->name == "super") {
            return nullptr;
        }
        // the classes sema does not model (type, property, staticmethod, classmethod,
        // bytearray, memoryview, slice): every attribute is of unknown type
        if (is_open_class(stub_cls->name)) {
            return nullptr;
        }
    }

    // a native class: its attributes are the members of its C++ metadata (the builder records the
    // methods of the class as members too), not the attribute tables of the class
    if (class_t->type_id > -1) {
        if (TypeExpr* native_t = native_attribute(n, class_t)) {
            return native_t;
        }
    }

    n->attrid = class_t->get_attribute(n->attr);
    if (n->attrid == -1) {
        // __getattr__ gives the attributes the class does not have
        int getattr_id = class_t->get_attribute(StringRef("__getattr__"));
        if (getattr_id != -1) {
            FunctionDef* fun = cast<FunctionDef>(class_t->attributes[getattr_id].stmt);
            return fun != nullptr && fun->type != nullptr ? read_result(fun->type->returns) : nullptr;
        }
        // `except BaseException as e: e.code`: the exception caught is often an instance of a
        // subclass (SystemExit), the attributes of the exceptions of builtins.pyi are not checked.
        // A native class answers the members of its metadata: the ones it does not have are the
        // ones it does not have (python does the same with a C extension type)
        if (!open_class(class_t) && !attribute_may_exist(class_t, n->attr) && !builtin_exception(class_t) &&
            (class_t->type_id == -1 || !native_member(n, class_t))) {
            SEMA_ERROR(n, AttributeError, class_t, n->attr);
        }
        return nullptr;
    }

    n->resolved          = &class_t->attributes[n->attrid];
    ClassDef::Attr& attr = class_t->attributes[n->attrid];

    // obj.prop: the value the property returns
    if (FunctionDef* fun = cast<FunctionDef>(attr.stmt)) {
        if (is_property(fun)) {
            n->resolved = nullptr;
            return fun->type != nullptr ? read_result(fun->type->returns) : nullptr;
        }
    }

    // a descriptor (its class defines __get__): the value __get__ returns
    if (FunctionDef* get = descriptor_method(attr.type, "__get__")) {
        n->resolved = nullptr;
        return get->type != nullptr ? read_result(get->type->returns) : nullptr;
    }

    if (attr.type != nullptr && is_type(attr.type, depth, LOC)) {
        return read_result(attr.type);
    }
    return nullptr;
}

FunctionDef* SemanticAnalyser::descriptor_method(TypeExpr* attr_t, const char* name) {
    if (attr_t == nullptr) {
        return nullptr;
    }
    ClassDef* cls = find_class(attr_t);
    if (cls == nullptr || builtin_stub().regular_class(cls) != nullptr) {
        return nullptr;
    }
    int id = cls->get_attribute(StringRef(name));
    return id != -1 ? cast<FunctionDef>(cls->attributes[id].stmt) : nullptr;
}

TypeExpr* SemanticAnalyser::attribute_assign(Attribute* n, int depth, TypeExpr* expected) {
    // self: Ref[class_t]
    n->ctx = ExprContext::Store;

    auto* type_t  = exec_with_ctx(ExprContext::Load, n->value, depth);
    auto* class_t = find_class(type_t);

    // an unknown value, a module, a class object, a builtin value: not checked
    if (class_t == nullptr) {
        return nullptr;
    }

    // obj.__class__ = C, obj.__dict__ = d: python checks the layout at runtime
    String attr_name = str(n->attr);
    if (attr_name == "__class__" || attr_name == "__dict__") {
        return nullptr;
    }

    // a class of builtins.pyi (object, Exception, ...) or of an imported module: shared by every
    // analysis of the process (and the threads of the VM), it is never changed (the types of this
    // module would dangle once it is freed, and another thread reads the same class)
    if (class_t->shared || builtin_stub().regular_class(class_t) != nullptr) {
        int attrid = class_t->get_attribute(n->attr);
        if (attrid > 0 && class_t->attributes[attrid].type != nullptr) {
            return class_t->attributes[attrid].type;
        }
        return nullptr;
    }

    // python creates the attribute (classes have no fixed set of attributes)
    n->attrid = class_t->get_attribute(n->attr);
    if (n->attrid == -1) {
        class_t->insert_attribute(n->attr, nullptr, expected);
        n->attrid = class_t->get_attribute(n->attr);
        return nullptr;
    }

    // Update attribute type when we are in an assignment
    ClassDef::Attr& attr = class_t->attributes[n->attrid];

    // obj.prop = value: the setter receives the value (not checked)
    if (FunctionDef* fun = cast<FunctionDef>(attr.stmt)) {
        if (is_property(fun)) {
            return nullptr;
        }
    }
    // a descriptor: __set__ receives the value, without it the instance gets the attribute
    if (descriptor_method(attr.type, "__get__") != nullptr ||
        descriptor_method(attr.type, "__set__") != nullptr) {
        return nullptr;
    }
    if (n->attrid > 0 && attr.type == nullptr) {
        attr.type = expected;
    }

    if (attr.type != nullptr && is_type(attr.type, depth, LOC)) {
        return attr.type;
    }
    // a shared class keeps the attributes it was declared with: the type of the store is not
    // recorded on it (another thread reads the same class, the type would dangle)
    return nullptr;
}

TypeExpr* SemanticAnalyser::subscript(Subscript* n, int depth) {
    // Generic type: list[i32], Dict[str, i32], ...
    if (generic_kind(bindings, n->value) != GenericKind::None) {
        // list[1, "a"], list[[int, str]]: a generic alias accepts any parameters at runtime
        bool old_unevaluated   = unevaluated_annotation;
        unevaluated_annotation = true;
        resolve_type(n, depth);
        unevaluated_annotation = old_unevaluated;
        return Type_t();
    }

    // a[i] = v (Store), a[i] += v (LoadStore)
    bool store = expr_context == ExprContext::Store || expr_context == ExprContext::LoadStore;

    auto* value_t = exec_with_ctx(ExprContext::Load, n->value, depth);
    auto* slice_t = exec_with_ctx(ExprContext::Load, n->slice, depth);

    if (value_t == nullptr) {
        return nullptr;
    }

    // a name sema could not resolve: the subscript is not reported again
    if (is_unresolved_type(value_t)) {
        return nullptr;
    }

    // a namespace given to exec / eval: the code it runs binds anything in it
    if (Name* name = cast<Name>(n->value)) {
        if (contains(namespace_dicts, name->id)) {
            return nullptr;
        }
    }

    // Box[i32], type[X], Iterable[T]: a class parameterized is a type
    if (equal(value_t, Type_t())) {
        return Type_t();
    }

    auto immutable = [&](String const& type_name) -> TypeExpr* {
        SEMA_ERROR(n,
                   TypeError,
                   fmt::format("TypeError: '{}' object does not support item assignment", type_name));
        return nullptr;
    };

    // Slicing returns the same container
    bool is_slice = n->slice != nullptr && n->slice->kind == NodeKind::Slice;

    switch (value_t->kind) {
    case NodeKind::ArrayType: {
        return is_slice ? value_t : cast<ArrayType>(value_t)->value;
    }
    case NodeKind::DictType: {
        // a key of any type can be looked up (`{3: "x"}[3.0]`, a str subclass): python hashes
        // and compares it, only a store is checked (on an annotated dict)
        auto* dict = cast<DictType>(value_t);
        if (store && slice_t != nullptr && dict->key != nullptr) {
            typecheck(n->slice, slice_t, nullptr, dict->key, LOC);
        }
        return dict->value;
    }
    case NodeKind::TupleType: {
        auto* tuple = cast<TupleType>(value_t);
        if (store) {
            return immutable("tuple");
        }
        if (is_slice) {
            return nullptr;
        }
        // constant index (x[1] or x[-1]), we know which element is accessed
        ExprNode* index = n->slice;
        int       sign  = 1;
        if (UnaryOp* unary = cast<UnaryOp>(index)) {
            if (unary->op == UnaryOperator::USub || unary->op == UnaryOperator::UAdd) {
                sign  = unary->op == UnaryOperator::USub ? -1 : 1;
                index = unary->operand;
            }
        }
        if (Constant* cst = cast<Constant>(index)) {
            if (cst->value.is_type<int32>()) {
                int idx = sign * cst->value.as<int32>();
                if (idx < 0) {
                    idx += int(tuple->types.size());
                }
                if (idx >= 0 && idx < tuple->types.size()) {
                    return tuple->types[idx];
                }
                SEMA_ERROR(n, IndexError, "tuple index out of range");
                return nullptr;
            }
        }
        return element_type(tuple);
    }
    case NodeKind::Name: {
        if (str(cast<Name>(value_t)->id) == "str") {
            if (store) {
                return immutable("str");
            }
            return value_t;
        }
        break;
    }
    default: break;
    }

    // User defined type: a[i] = v calls __setitem__(self, key, value)
    ClassDef*    cls    = nullptr;
    FunctionDef* getter = nullptr;

    if (expr_context == ExprContext::Store) {
        FunctionDef* setter     = nullptr;
        std::tie(cls, setter)   = find_method(value_t, "__setitem__", depth);
        if (cls != nullptr && setter == nullptr) {
            // class Registry(dict): the __setitem__ of the builtin base
            if (builtin_base(cls) != nullptr || open_class(cls) ||
                attribute_may_exist(cls, StringRef("__setitem__"))) {
                return nullptr;
            }
            return immutable(str(cls->name));
        }
        if (setter != nullptr && setter->type != nullptr && setter->type->args.size() == 3) {
            return setter->type->args[2];
        }
        return nullptr;
    }

    std::tie(cls, getter) = find_method(value_t, "__getitem__", depth);

    if (getter != nullptr && getter->type != nullptr) {
        return getter->type->returns;
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::starred(Starred* n, int depth) {
    // value should be of an expandable type,
    // *a expands to the elements of a, the container type is forwarded
    if (allowed_starred != n) {
        SEMA_ERROR(n, SemaSyntaxError, "can't use starred expression here");
    }
    allowed_starred = nullptr;
    return exec(n->value, depth);
}

// an element of a tuple, list, set or of the bases of a class: `*a` is allowed there
TypeExpr* SemanticAnalyser::exec_element(ExprNode* elt, int depth) {
    if (elt != nullptr && elt->kind == NodeKind::Starred) {
        allowed_starred = elt;
    }
    return exec(elt, depth);
}
// The names a target binds: a, (a, b), [a, *b]
static void collect_target_names(ExprNode* target, Array<StringRef>& out) {
    if (target == nullptr) {
        return;
    }
    switch (target->kind) {
    case NodeKind::Name: out.push_back(cast<Name>(target)->id); break;
    case NodeKind::Starred: collect_target_names(cast<Starred>(target)->value, out); break;
    case NodeKind::TupleExpr:
        for (ExprNode* elt: cast<TupleExpr>(target)->elts) {
            collect_target_names(elt, out);
        }
        break;
    case NodeKind::ListExpr:
        for (ExprNode* elt: cast<ListExpr>(target)->elts) {
            collect_target_names(elt, out);
        }
        break;
    default: break;
    }
}

// The target expressions a single statement binds: the targets of an assignment, an annotated
// assignment, an augmented assignment, the target of a `for`, the `as` names of a `with`, the
// nested blocks of a `if` / `while` / `try` / `match`. The class body records the target of the
// binding of an attribute as the related location of the report of the "one name, one type" rule
static void collect_binding_target_nodes(StmtNode* stmt, Array<ExprNode*>& out);
static void collect_binding_target_nodes_list(Array<StmtNode*> const& body,
                                              Array<ExprNode*>&        out);

static void collect_binding_target_nodes(StmtNode* stmt, Array<ExprNode*>& out) {
    if (stmt == nullptr) {
        return;
    }
    switch (stmt->kind) {
    case NodeKind::Assign:
        for (ExprNode* target: cast<Assign>(stmt)->targets) {
            out.push_back(target);
        }
        break;
    case NodeKind::AnnAssign:
        out.push_back(cast<AnnAssign>(stmt)->target);
        break;
    case NodeKind::AugAssign:
        out.push_back(cast<AugAssign>(stmt)->target);
        break;
    case NodeKind::For: {
        For* loop = cast<For>(stmt);
        out.push_back(loop->target);
        collect_binding_target_nodes_list(loop->body, out);
        collect_binding_target_nodes_list(loop->orelse, out);
        break;
    }
    case NodeKind::While:
        collect_binding_target_nodes_list(cast<While>(stmt)->body, out);
        collect_binding_target_nodes_list(cast<While>(stmt)->orelse, out);
        break;
    case NodeKind::If: {
        If* cond = cast<If>(stmt);
        collect_binding_target_nodes_list(cond->body, out);
        for (Array<StmtNode*> const& branch: cond->bodies) {
            collect_binding_target_nodes_list(branch, out);
        }
        collect_binding_target_nodes_list(cond->orelse, out);
        break;
    }
    case NodeKind::With: {
        With* with = cast<With>(stmt);
        for (WithItem const& item: with->items) {
            if (item.optional_vars.has_value()) {
                out.push_back(item.optional_vars.value());
            }
        }
        collect_binding_target_nodes_list(with->body, out);
        break;
    }
    case NodeKind::Try: {
        Try* block = cast<Try>(stmt);
        collect_binding_target_nodes_list(block->body, out);
        for (ExceptHandler const& handler: block->handlers) {
            collect_binding_target_nodes_list(handler.body, out);
        }
        collect_binding_target_nodes_list(block->orelse, out);
        collect_binding_target_nodes_list(block->finalbody, out);
        break;
    }
    case NodeKind::Match:
        for (MatchCase const& branch: cast<Match>(stmt)->cases) {
            collect_binding_target_nodes_list(branch.body, out);
        }
        break;
    default: break;
    }
}

static void collect_binding_target_nodes_list(Array<StmtNode*> const& body,
                                              Array<ExprNode*>&        out) {
    for (StmtNode* stmt: body) {
        collect_binding_target_nodes(stmt, out);
    }
}

// The names the statements of a body bind, and the targets they bind them with. A `def` or a
// `class` of the body is the name it binds (a method of the class, a nested class), its body is
// not walked: the names it binds are its own. `for_targets` holds the names bound by the target
// of a `for`, at any depth of the body: that binding does not fix the type of the name (the
// loop binds it again at every step), the class body records the attribute of such a name as
// unknown until a binding of it carries a type sema knows. The name of an `except E as e` is not
// a target: trystmt unbinds it at the end of the handler, it is not a binding of the scope the
// class body records. A `del` of a name is collected at any depth of the body: python has no
// block scope, a `del` of an `if` or of a `try` unbinds the name of the class body too
static void collect_bound_targets(Array<StmtNode*> const& body, Array<StringRef>& out,
                                  Array<StringRef>& globals, Array<StringRef>& for_targets,
                                  Array<StringRef>& unbound) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        switch (stmt->kind) {
        case NodeKind::FunctionDef:
            out.push_back(cast<FunctionDef>(stmt)->store_as != StringRef()
                              ? cast<FunctionDef>(stmt)->store_as
                              : cast<FunctionDef>(stmt)->name);
            break;
        case NodeKind::ClassDef:
            out.push_back(cast<ClassDef>(stmt)->store_as != StringRef()
                              ? cast<ClassDef>(stmt)->store_as
                              : cast<ClassDef>(stmt)->name);
            break;
        case NodeKind::Global:
            for (Identifier const& name: cast<Global>(stmt)->names) {
                globals.push_back(name);
            }
            break;
        // `del x`: the name the statement unbinds (the class body records it as the attribute
        // that is gone, the next binding of it is its first one sema knows)
        case NodeKind::Delete:
            for (ExprNode* target: cast<Delete>(stmt)->targets) {
                collect_target_names(target, unbound);
            }
            break;
        case NodeKind::Assign:
            for (ExprNode* target: cast<Assign>(stmt)->targets) {
                collect_target_names(target, out);
            }
            break;
        case NodeKind::AnnAssign:
            collect_target_names(cast<AnnAssign>(stmt)->target, out);
            break;
        case NodeKind::AugAssign:
            collect_target_names(cast<AugAssign>(stmt)->target, out);
            break;
        case NodeKind::TypeAlias:
            out.push_back(cast<TypeAlias>(stmt)->name);
            break;
        case NodeKind::Import:
            for (Alias const& alias: cast<Import>(stmt)->names) {
                if (alias.asname.has_value()) {
                    out.push_back(alias.asname.value());
                } else {
                    String      name(str(alias.name));
                    std::size_t dot = name.find('.');
                    out.push_back(StringRef(dot == String::npos ? name : name.substr(0, dot)));
                }
            }
            break;
        case NodeKind::ImportFrom:
            for (Alias const& alias: cast<ImportFrom>(stmt)->names) {
                out.push_back(alias.asname.has_value() ? alias.asname.value() : alias.name);
            }
            break;
        case NodeKind::For: {
            For* loop = cast<For>(stmt);
            collect_target_names(loop->target, out);
            // the target of the loop: a binding that does not fix the type of the names
            collect_target_names(loop->target, for_targets);
            collect_bound_targets(loop->body, out, globals, for_targets, unbound);
            collect_bound_targets(loop->orelse, out, globals, for_targets, unbound);
            break;
        }
        case NodeKind::While:
            collect_bound_targets(cast<While>(stmt)->body, out, globals, for_targets, unbound);
            collect_bound_targets(cast<While>(stmt)->orelse, out, globals, for_targets, unbound);
            break;
        case NodeKind::If: {
            If* cond = cast<If>(stmt);
            collect_bound_targets(cond->body, out, globals, for_targets, unbound);
            for (Array<StmtNode*> const& branch: cond->bodies) {
                collect_bound_targets(branch, out, globals, for_targets, unbound);
            }
            collect_bound_targets(cond->orelse, out, globals, for_targets, unbound);
            break;
        }
        case NodeKind::With: {
            With* with = cast<With>(stmt);
            for (WithItem const& item: with->items) {
                if (item.optional_vars.has_value()) {
                    collect_target_names(item.optional_vars.value(), out);
                }
            }
            collect_bound_targets(with->body, out, globals, for_targets, unbound);
            break;
        }
        case NodeKind::Try: {
            Try* block = cast<Try>(stmt);
            collect_bound_targets(block->body, out, globals, for_targets, unbound);
            for (ExceptHandler const& handler: block->handlers) {
                collect_bound_targets(handler.body, out, globals, for_targets, unbound);
            }
            collect_bound_targets(block->orelse, out, globals, for_targets, unbound);
            collect_bound_targets(block->finalbody, out, globals, for_targets, unbound);
            break;
        }
        case NodeKind::Match:
            for (MatchCase const& branch: cast<Match>(stmt)->cases) {
                collect_bound_targets(branch.body, out, globals, for_targets, unbound);
            }
            break;
        default: break;
        }
    }
}

// The names bound by statements; `scope` is false inside the functions and classes of the
// module, only their `global` declarations bind module names there
static void collect_bound_names(Array<StmtNode*> const& body, Array<StringRef>& out, bool scope,
                                Array<StringRef>& globals) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        switch (stmt->kind) {
        case NodeKind::FunctionDef: {
            FunctionDef* def = cast<FunctionDef>(stmt);
            if (scope) {
                out.push_back(def->store_as != StringRef() ? def->store_as : def->name);
            }
            collect_bound_names(def->body, out, false, globals);
            break;
        }
        case NodeKind::ClassDef: {
            ClassDef* cls = cast<ClassDef>(stmt);
            if (scope) {
                out.push_back(cls->store_as != StringRef() ? cls->store_as : cls->name);
            }
            collect_bound_names(cls->body, out, false, globals);
            break;
        }
        case NodeKind::Global:
            for (Identifier const& name: cast<Global>(stmt)->names) {
                out.push_back(name);
                globals.push_back(name);
            }
            break;
        case NodeKind::Assign:
            if (scope) {
                for (ExprNode* target: cast<Assign>(stmt)->targets) {
                    collect_target_names(target, out);
                }
            }
            break;
        case NodeKind::AnnAssign:
            if (scope) {
                collect_target_names(cast<AnnAssign>(stmt)->target, out);
            }
            break;
        case NodeKind::AugAssign:
            if (scope) {
                collect_target_names(cast<AugAssign>(stmt)->target, out);
            }
            break;
        case NodeKind::TypeAlias:
            if (scope) {
                out.push_back(cast<TypeAlias>(stmt)->name);
            }
            break;
        case NodeKind::Import:
            if (scope) {
                for (Alias const& alias: cast<Import>(stmt)->names) {
                    if (alias.asname.has_value()) {
                        out.push_back(alias.asname.value());
                    } else {
                        String      name(str(alias.name));
                        std::size_t dot = name.find('.');
                        out.push_back(StringRef(dot == String::npos ? name : name.substr(0, dot)));
                    }
                }
            }
            break;
        case NodeKind::ImportFrom:
            if (scope) {
                for (Alias const& alias: cast<ImportFrom>(stmt)->names) {
                    out.push_back(alias.asname.has_value() ? alias.asname.value() : alias.name);
                }
            }
            break;
        case NodeKind::For: {
            For* loop = cast<For>(stmt);
            if (scope) {
                collect_target_names(loop->target, out);
            }
            collect_bound_names(loop->body, out, scope, globals);
            collect_bound_names(loop->orelse, out, scope, globals);
            break;
        }
        case NodeKind::While:
            collect_bound_names(cast<While>(stmt)->body, out, scope, globals);
            collect_bound_names(cast<While>(stmt)->orelse, out, scope, globals);
            break;
        case NodeKind::If: {
            If* cond = cast<If>(stmt);
            collect_bound_names(cond->body, out, scope, globals);
            for (Array<StmtNode*> const& branch: cond->bodies) {
                collect_bound_names(branch, out, scope, globals);
            }
            collect_bound_names(cond->orelse, out, scope, globals);
            break;
        }
        case NodeKind::With: {
            With* with = cast<With>(stmt);
            if (scope) {
                for (WithItem const& item: with->items) {
                    if (item.optional_vars.has_value()) {
                        collect_target_names(item.optional_vars.value(), out);
                    }
                }
            }
            collect_bound_names(with->body, out, scope, globals);
            break;
        }
        case NodeKind::Try: {
            Try* block = cast<Try>(stmt);
            collect_bound_names(block->body, out, scope, globals);
            for (ExceptHandler const& handler: block->handlers) {
                if (scope && handler.name.has_value()) {
                    out.push_back(handler.name.value());
                }
                collect_bound_names(handler.body, out, scope, globals);
            }
            collect_bound_names(block->orelse, out, scope, globals);
            collect_bound_names(block->finalbody, out, scope, globals);
            break;
        }
        case NodeKind::Match:
            for (MatchCase const& branch: cast<Match>(stmt)->cases) {
                collect_bound_names(branch.body, out, scope, globals);
            }
            break;
        default: break;
        }
    }
}

// The `global` statements a module holds: the ones of the bodies of its functions and classes and
// of the blocks of its body (an `if`, a `while`, a `try`, ...). They are the module variables the
// functions of the module bind without any statement at module level binding them: python makes
// them names of the module, the bodies of the functions see them (see SemanticAnalyser::module)
static void collect_global_declarations(Array<StmtNode*> const& body, Array<StmtNode*>& out) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        switch (stmt->kind) {
        case NodeKind::Global:
            out.push_back(stmt);
            break;
        case NodeKind::FunctionDef:
            collect_global_declarations(cast<FunctionDef>(stmt)->body, out);
            break;
        case NodeKind::ClassDef:
            collect_global_declarations(cast<ClassDef>(stmt)->body, out);
            break;
        case NodeKind::If: {
            If* cond = cast<If>(stmt);
            collect_global_declarations(cond->body, out);
            for (Array<StmtNode*> const& branch: cond->bodies) {
                collect_global_declarations(branch, out);
            }
            collect_global_declarations(cond->orelse, out);
            break;
        }
        case NodeKind::While:
            collect_global_declarations(cast<While>(stmt)->body, out);
            collect_global_declarations(cast<While>(stmt)->orelse, out);
            break;
        case NodeKind::For:
            collect_global_declarations(cast<For>(stmt)->body, out);
            collect_global_declarations(cast<For>(stmt)->orelse, out);
            break;
        case NodeKind::With:
            collect_global_declarations(cast<With>(stmt)->body, out);
            break;
        case NodeKind::Try: {
            Try* block = cast<Try>(stmt);
            collect_global_declarations(block->body, out);
            for (ExceptHandler const& handler: block->handlers) {
                collect_global_declarations(handler.body, out);
            }
            collect_global_declarations(block->orelse, out);
            collect_global_declarations(block->finalbody, out);
            break;
        }
        case NodeKind::Match:
            for (MatchCase const& branch: cast<Match>(stmt)->cases) {
                collect_global_declarations(branch.body, out);
            }
            break;
        default: break;
        }
    }
}

// The forward references of the module: the names the module binds with a `def` or a `class`
// (in source order, the last binding of a name is the one a forward reference gives). The bodies
// of the functions and the classes are not walked: the names they bind (a nested function, a
// method) are not names of the module, they are not visible from the module
static void collect_forward_names(Array<StmtNode*> const& body, Array<ForwardName>& out) {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        switch (stmt->kind) {
        case NodeKind::FunctionDef: {
            FunctionDef* def = cast<FunctionDef>(stmt);
            if (def->store_as == StringRef()) {
                out.push_back({def->name, def, false});
            }
            break;
        }
        case NodeKind::ClassDef: {
            ClassDef* cls = cast<ClassDef>(stmt);
            if (cls->store_as == StringRef()) {
                out.push_back({cls->name, cls, true});
            }
            break;
        }
        case NodeKind::If: {
            If* cond = cast<If>(stmt);
            collect_forward_names(cond->body, out);
            for (Array<StmtNode*> const& branch: cond->bodies) {
                collect_forward_names(branch, out);
            }
            collect_forward_names(cond->orelse, out);
            break;
        }
        case NodeKind::While:
            collect_forward_names(cast<While>(stmt)->body, out);
            collect_forward_names(cast<While>(stmt)->orelse, out);
            break;
        case NodeKind::With:
            collect_forward_names(cast<With>(stmt)->body, out);
            break;
        case NodeKind::Try: {
            Try* block = cast<Try>(stmt);
            collect_forward_names(block->body, out);
            for (ExceptHandler const& handler: block->handlers) {
                collect_forward_names(handler.body, out);
            }
            collect_forward_names(block->orelse, out);
            collect_forward_names(block->finalbody, out);
            break;
        }
        case NodeKind::Match:
            for (MatchCase const& branch: cast<Match>(stmt)->cases) {
                collect_forward_names(branch.body, out);
            }
            break;
        default: break;
        }
    }
}

// The module level definitions are bound before the module body is analysed: a function or a
// method can use a class or a function defined after it (its type is unknown until it is
// analysed, a class is a type). The forward bindings come first, the real ones shadow them
void SemanticAnalyser::bind_forward_names(Array<StmtNode*> const& body) {
    forward_names.clear();
    collect_forward_names(body, forward_names);
    for (ForwardName const& name: forward_names) {
        // a class is a type (Type_t()), the type of a function is its arrow, not known yet
        bindings.add(name.name, name.value, name.is_class ? Type_t() : nullptr, -1, -1, true);
    }
}

// the forward bindings are dropped: the module level bindings are the real ones
void SemanticAnalyser::unbind_forward_names() {
    bindings.drop_forward();
    forward_names.clear();
}

bool SemanticAnalyser::is_module_name(StringRef name) const { return contains(module_names, name); }

TypeExpr* SemanticAnalyser::name(Name* n, int depth) {
    BindingEntry const* entry = lookup(n);
    // the names of builtins.pyi are shared by every analysis (and thread): not written
    if (!n->shared) {
        n->ctx = expr_context;
    }

    // remember the uses for `global x` / `nonlocal x` declared after them
    if (!scope_declarations.empty()) {
        scope_declarations[scope_declarations.size() - 1].used.push_back(n->id);
    }

    if (entry) {
        if (!n->shared) {
            n->type = entry->type;
        }
        // the type of a name of a module this analysis does not own is a node of its AST: the
        // type of the use is copied of this analysis (own_type), the binding keeps the node it
        // read (the module it belongs to outlives the analysis of the module that read it)
        return own_type(entry->type);
    }

    if (expr_context == ExprContext::Store) {
        add_name(n, nullptr, nullptr);
        return nullptr;
    }

    // Generic type used without parameters: `a: list = []`
    if (generic_kind(bindings, n) != GenericKind::None) {
        return Type_t();
    }

    // a function using a module name bound later (a function or a class defined below it):
    // the name is bound when the function runs. A name a `global` declaration binds is bound
    // if the function (or class body) declaring it ran
    if ((!function_scopes.empty() && is_module_name(n->id)) || contains(global_names, n->id)) {
        // a class defined below: its type is the class (a class is a type), the body of the
        // function can use it; the type of a function is its arrow, known once it is analysed
        BindingEntry const* forward = bindings.forward(n->id);
        if (forward != nullptr && cast<ClassDef>(forward->value) != nullptr) {
            return Type_t();
        }
        return nullptr;
    }

    if (unknown_name_is_error(n)) {
        // a module name used before its definition (a forward reference at module level):
        // python reports a NameError. The object types of builtins.pyi (range, generator[T],
        // dict_keys[T], ...) are not bound: their name is a type in an annotation, not a value
        if (protocol_name(n).empty()) {
            SEMA_ERROR(n, NameError, n, n->id);
            mark_unresolved(n);
        }
    }
    return nullptr;

#if 0
    for(BindingEntry const& entry: bindings.bindings) {
        if (entry.name == n->id) {
            return entry.type;
        }
    }
    return nullptr;

    if (n->ctx == ExprContext::Store) {
        auto id  = bindings.add(n->id, n, nullptr);
        n->varid = id;
        n->size  = int(bindings.bindings.size());

        kwdebug(semalog, "Storing value for {} ({})", n->id, n->varid);
    } else {
        // Both delete & Load requires the variable to be defined first
        n->varid   = bindings.get_varid(n->id);
        n->size    = int(bindings.bindings.size());
        n->offset  = int(bindings.bindings.size()) - n->varid;
        n->dynamic = bindings.is_dynamic(n->varid);

        if (n->varid == -1) {
            kwdebug(semalog, "Value {} not found", n->id);
            SEMA_ERROR(n, NameError, n, n->id);
        }
    }

    // lyassert(n->varid != -1, "Should have been founds");

    auto* t = bindings.get_type(n->varid);
    if (t == nullptr) {
        kwdebug(semalog, "Value {} does not have a type", n->id);
    } else {
        kwdebug(semalog, "Loading value {}: {} of type {}", n->id, n->varid, str(t));
    }
    if (t->kind == NodeKind::Exported) {
        return exec(t, depth);
    }
    return t;
#endif
}

TypeExpr* SemanticAnalyser::comment(Comment* n, int depth) { return nullptr; }

TypeExpr* SemanticAnalyser::xml(XML* n, int depth) {
    // Resolve names / check the embedded expressions
    for (Keyword& attr: n->attributes) {
        exec(attr.value, depth);
    }
    for (ExprNode* child: n->children) {
        exec(child, depth);
    }
    // TODO: there is no XML runtime type yet
    return nullptr;
}

TypeExpr* SemanticAnalyser::listexpr(ListExpr* n, int depth) {
    ElementJoin values;
    for (int i = 0; i < n->elts.size(); i++) {
        TypeExpr* val_type = exec_element(n->elts[i], depth);
        if (val_type != nullptr && is_type(val_type, depth, LOC)) {
            values.add(*this, val_type);
        }
    }

    ArrayType* type = n->new_object<ArrayType>();
    type->value     = values.type;
    return type;
}
TypeExpr* SemanticAnalyser::tupleexpr(TupleExpr* n, int depth) {
    TupleType* type = n->new_object<TupleType>();
    type->types.reserve(n->elts.size());

    for (int i = 0; i < n->elts.size(); i++) {
        TypeExpr* val_t = exec_element(n->elts[i], depth);

        if (val_t == nullptr) {
            // FIXME Could not find tyep for n->elts[i]

        } else if (!is_type(val_t, depth, LOC)) {
            val_t = nullptr;
        }

        type->types.push_back(val_t);
    }

    n->type = type;
    return type;
}
TypeExpr* SemanticAnalyser::slice(Slice* n, int depth) {
    exec<TypeExpr*>(n->lower, depth);
    exec<TypeExpr*>(n->upper, depth);
    exec<TypeExpr*>(n->step, depth);
    return nullptr;
}

// name : annotation = value
// void SemanticAnalyser::add_argument(
//     Identifier const& name, TypeExpr* annotation, ExprNode* value, Arrow* arrow, int depth) {

//     TypeExpr* value_t = exec(value, depth);

// }

bool is_staticmethod(FunctionDef* def) { return has_decorator(def, "staticmethod"); }

bool transparent_decorators(FunctionDef* def) {
    static const char* names[] = {"staticmethod", "classmethod", "property", "cached_property",
                                  "abstractmethod", "overload", "override", "final",
                                  "setter", "getter", "deleter", "wraps"};
    for (Decorator const& deco: def->decorator_list) {
        ExprNode* expr = deco.expr;
        // @functools.wraps(fn)
        if (Call* call = cast<Call>(expr)) {
            expr = call->func;
        }
        String id;
        if (Name* name = cast<Name>(expr)) {
            id = str(name->id);
        } else if (Attribute* attr = cast<Attribute>(expr)) {
            id = str(attr->attr);
        }
        bool known = false;
        for (const char* name: names) {
            known = known || id == name;
        }
        if (!known) {
            return false;
        }
    }
    return true;
}

bool is_classmethod(FunctionDef* def) {
    String name = str(def->name);
    return has_decorator(def, "classmethod") || name == "__init_subclass__" ||
           name == "__class_getitem__";
}

void SemanticAnalyser::add_arguments(Arguments& args, Arrow* arrow, ClassDef* def, int depth, bool first_is_class) {
    int i = 0;
    TypeExpr* class_t = nullptr;
    if (def != nullptr) {
        // cls of a classmethod is the class (a type), self is an instance
        class_t = first_is_class ? Type_t() : make_ref(arrow, str(def->name), Type_t());
    }

    args.visit([&](ArgumentIter<false> const& iter) {
        // *args: Array[T], **kwargs: Dict[str, T]
        // they are not part of the positional signature
        if (in(iter.kind, ArgumentKind::VarArg, ArgumentKind::KwArg)) {
            TypeExpr* ann_t = nullptr;
            // *args: *tuple[int, str], the type of args itself; *args: *Ts, its elements are unknown
            TypeExpr* unpacked_t = nullptr;
            if (iter.arg.annotation.has_value()) {
                bool      valid      = false;
                ExprNode* annotation = iter.arg.annotation.value();
                Starred*  star       = iter.kind == ArgumentKind::VarArg ? cast<Starred>(annotation) : nullptr;
                TypeExpr* type       = resolve_annotation(star != nullptr ? star->value : annotation, depth, valid);
                if (valid && star == nullptr) {
                    ann_t = type;
                } else if (valid && cast<TupleType>(type) != nullptr) {
                    unpacked_t = type;
                }
            }

            TypeExpr* arg_t = nullptr;
            if (unpacked_t != nullptr) {
                arg_t = unpacked_t;
            } else if (iter.kind == ArgumentKind::VarArg) {
                ArrayType* type = arrow->new_object<ArrayType>();
                type->value     = ann_t;
                arg_t           = type;
            } else {
                DictType* type = arrow->new_object<DictType>();
                type->key      = make_ref(type, "str", Type_t());
                type->value    = ann_t;
                arg_t          = type;
            }

            add_name(iter.arg.arg, nullptr, arg_t);
            // the arrow takes any number of positional (`*`) or keyword (`**`) arguments
            if (arrow != nullptr) {
                arrow->defaults[StringRef(iter.kind == ArgumentKind::VarArg ? "*" : "**")] = true;
            }
            // an unannotated `*args` / `**kwargs` does not fix the type of the name: the
            // elements of the value are unknown
            if (arg_t == nullptr && !iter.arg.annotation.has_value()) {
                mark_open_type(iter.arg.arg, nullptr);
            }
            return;
        }

        TypeExpr* ann_t = nullptr;
        TypeExpr* val_t = nullptr;

        bool ann_v = false;

        if(iter.arg.annotation.has_value()) {
            ann_t = resolve_annotation(iter.arg.annotation.value(), depth, ann_v);
        }

        if (iter.value) {
            auto evaluated = class_defaults.find(iter.value);
            val_t          = evaluated != class_defaults.end() ? evaluated->second : exec(iter.value, depth);
        }

        if (ann_v && val_t) {
            typecheck(nullptr, ann_t, iter.value, val_t, LOC);
        }

        TypeExpr* arg_t = ann_v ? ann_t: val_t;

        // First argument might be self: cls
        if (def != nullptr && i == 0 && class_t) {
            if (arg_t && !first_is_class) {
                typecheck(nullptr, arg_t, nullptr, class_t, LOC);
            }
            arg_t = class_t;
        }
        
        // we could populate the default value here
        // but we would not want sema to think this is a constant
        add_name(iter.arg.arg, nullptr, arg_t);
        if (ann_v) {
            bindings.bindings[bindings.bindings.size() - 1].annotated = true;
            // the annotation of the parameter fixes its type: a later binding of it in the
            // signature of the function is checked against it
            mark_type_known(iter.arg.arg);
        }
        // an unannotated parameter does not fix the type of the name: the value of the call is
        // not known here, the next binding of it is its first one sema knows
        if (arg_t == nullptr && !iter.arg.annotation.has_value()) {
            mark_open_type(iter.arg.arg, nullptr);
            // the parameter of the signature is the binding that did not fix the type of the
            // name: the first binding of the body is its first one sema knows
            mark_open_binding(iter.arg.arg, arrow);
        }

        if (arrow != nullptr) {
            arrow->names.push_back(iter.arg.arg);
            // the arguments of the signature that are given by keyword only (the ones that
            // take any argument, `*` and `**`, are not part of the signature)
            arrow->kwonly.push_back(iter.kind == ArgumentKind::KwOnly);
            // optional in a call: a parameter with a default value. A keyword only parameter
            // without a default is required: the call of a function value must give it
            if (iter.value != nullptr) {
                arrow->defaults[iter.arg.arg] = true;
            }

            if (!arrow->add_arg_type(arg_t)) {
                SEMA_ERROR(
                    arrow, TypeError, fmt::format("Cannot have a function type refer to itself"));
            }
        }

        i += 1;
    });
}

// @no_type_check / @typing.no_type_check: the annotations are not types
static bool no_type_check(FunctionDef* def) {
    for (Decorator const& deco: def->decorator_list) {
        ExprNode* expr = deco.expr;
        if (Name* name = cast<Name>(expr)) {
            if (str(name->id) == "no_type_check") {
                return true;
            }
        } else if (Attribute* attr = cast<Attribute>(expr)) {
            if (str(attr->attr) == "no_type_check") {
                return true;
            }
        }
    }
    return false;
}

Arrow* SemanticAnalyser::functiondef_arrow(FunctionDef* n, StmtNode* class_t, int depth) {
    Arrow* type = n->new_object<Arrow>();

    bool old_ignore    = ignore_annotations;
    ignore_annotations = no_type_check(n);
    struct RestoreIgnore {
        bool& slot;
        bool  saved;
        ~RestoreIgnore() { slot = saved; }
    } restore_ignore{ignore_annotations, old_ignore};

    {
        PopGuard ctx(semactx, SemaContext{false, true});

        if (n->returns.has_value()) {
            bool  valid    = false;
            auto* return_t = resolve_annotation(n->returns.value(), depth, valid);

            if (valid) {
                type->returns = return_t;
            }
        }

        // The arguments will be rolled back

        ClassDef* cls       = cast<ClassDef>(class_t);
        bool      first_cls = false;
        if (cls != nullptr && is_staticmethod(n)) {
            cls = nullptr;  // no self
        } else if (cls != nullptr && (is_classmethod(n) || str(n->name) == "__new__")) {
            // __new__ is a static method whose first argument is the class
            first_cls = true;
        }
        add_arguments(n->args, type, cls, depth, first_cls);
        // the private parameters of a method are mangled (def f(self, __a): _A__a=1)
        if (ClassDef* owner = cast<ClassDef>(class_t)) {
            method_classes[n] = str(owner->name);
        }
        // --
    }

    return type;
}

String SemanticAnalyser::generate_function_name(FunctionDef* n) {
    // Generate the function name
    String funname = String(n->name);
    if (namespaces.size() > 0) {
        String cls_namespace = join(".", namespaces);
        funname              = fmtstr("{}.{}", cls_namespace, funname);
    }

    return funname;
}

Array<TypeExpr*> SemanticAnalyser::exec_body(Array<StmtNode*>& body, int depth) {

    Array<TypeExpr*> types;
    for (auto* stmt: body) {
        TypeExpr* tp = exec(stmt, depth);
        if (tp != nullptr) {
            types.push_back(tp);
        }
    }
    return types;
}

// Control flow: true when running `body` never reaches its end
// (every path returns, raises or loops forever)
static bool always_terminates(Array<StmtNode*> const& body);

// a `break` that exits the loop whose body is `body` (not a nested loop)
static bool has_break(Array<StmtNode*> const& body) {
    for (StmtNode* stmt: body) {
        switch (stmt->kind) {
        case NodeKind::Break: return true;
        case NodeKind::If: {
            If* n = cast<If>(stmt);
            if (has_break(n->body) || has_break(n->orelse)) {
                return true;
            }
            for (auto const& b: n->bodies) {
                if (has_break(b)) {
                    return true;
                }
            }
            break;
        }
        case NodeKind::Inline:
            if (has_break(cast<Inline>(stmt)->body)) {
                return true;
            }
            break;
        case NodeKind::With:
            if (has_break(cast<With>(stmt)->body)) {
                return true;
            }
            break;
        case NodeKind::Try: {
            Try* n = cast<Try>(stmt);
            if (has_break(n->body) || has_break(n->orelse) || has_break(n->finalbody)) {
                return true;
            }
            for (auto const& h: n->handlers) {
                if (has_break(h.body)) {
                    return true;
                }
            }
            break;
        }
        case NodeKind::Match:
            for (auto const& c: cast<Match>(stmt)->cases) {
                if (has_break(c.body)) {
                    return true;
                }
            }
            break;
        default: break;  // nested loops own their breaks
        }
    }
    return false;
}

static bool is_constant_bool(ExprNode* expr, bool value) {
    Constant* cst = cast<Constant>(expr);
    return cst != nullptr && cst->value.is_type<bool>() && cst->value.as<bool>() == value;
}

static bool stmt_terminates(StmtNode* stmt) {
    switch (stmt->kind) {
    case NodeKind::Return:
    case NodeKind::Raise: return true;
    case NodeKind::Assert: return is_constant_bool(cast<Assert>(stmt)->test, false);
    case NodeKind::If: {
        If* n = cast<If>(stmt);
        if (n->orelse.empty() || !always_terminates(n->body) || !always_terminates(n->orelse)) {
            return false;
        }
        for (auto const& b: n->bodies) {
            if (!always_terminates(b)) {
                return false;
            }
        }
        return true;
    }
    case NodeKind::While: {
        // while True: without break
        While* n = cast<While>(stmt);
        return is_constant_bool(n->test, true) && !has_break(n->body);
    }
    case NodeKind::With: return always_terminates(cast<With>(stmt)->body);
    case NodeKind::Inline: return always_terminates(cast<Inline>(stmt)->body);
    case NodeKind::Try: {
        Try* n = cast<Try>(stmt);
        if (always_terminates(n->finalbody)) {
            return true;
        }
        if (!always_terminates(n->body) && !always_terminates(n->orelse)) {
            return false;
        }
        for (auto const& h: n->handlers) {
            if (!always_terminates(h.body)) {
                return false;
            }
        }
        return true;
    }
    case NodeKind::Match: {
        // every case terminates and one of them always matches (`case _:`)
        Match* n           = cast<Match>(stmt);
        bool   irrefutable = false;
        for (auto const& c: n->cases) {
            if (!always_terminates(c.body)) {
                return false;
            }
            MatchAs* as = cast<MatchAs>(c.pattern);
            irrefutable = irrefutable || (as != nullptr && !as->pattern.has_value() && !c.guard.has_value());
        }
        return irrefutable;
    }
    default: return false;
    }
}

static bool always_terminates(Array<StmtNode*> const& body) {
    for (StmtNode* stmt: body) {
        if (stmt_terminates(stmt)) {
            return true;
        }
    }
    return false;
}

static ExprNode* optional_value(Optional<ExprNode*> const& opt) {
    return opt.has_value() ? opt.value() : nullptr;
}

// The functions that never return (python's `exit()` / `quit()`, `sys.exit()`): the code after
// the call is not reached. The modules of the register VM are bound with an unknown content, so
// `sys.exit` cannot be typed NoReturn: the names the termination analysis knows are the builtins
// (builtins.pyi declares `exit` / `quit`), and a name the module binds itself is not one of them
static bool no_return_call(ExprNode* expr) {
    Call* call = cast<Call>(expr);
    if (call == nullptr) {
        return false;
    }
    StringRef name;
    if (Name* fun = cast<Name>(call->func)) {
        name = fun->id;
    } else if (Attribute* attr = cast<Attribute>(call->func)) {
        name = attr->attr;
    }
    return name == StringRef("exit") || name == StringRef("quit");
}

// a call of a function that never returns written in the body (the calls inside an expression are
// not looked at: `return exit(1)` is a return, the end of the body is not reachable anyway)
bool SemanticAnalyser::calls_no_return(Array<StmtNode*> const& body) const {
    for (StmtNode* stmt: body) {
        if (stmt == nullptr) {
            continue;
        }
        switch (stmt->kind) {
        case NodeKind::Expr:
            if (no_return_call(cast<Expr>(stmt)->value)) {
                return true;
            }
            break;
        case NodeKind::Assign:
            if (no_return_call(cast<Assign>(stmt)->value)) {
                return true;
            }
            break;
        case NodeKind::AnnAssign:
            if (no_return_call(optional_value(cast<AnnAssign>(stmt)->value))) {
                return true;
            }
            break;
        case NodeKind::If: {
            If* n = cast<If>(stmt);
            if (no_return_call(n->test) || calls_no_return(n->body) || calls_no_return(n->orelse)) {
                return true;
            }
            for (Array<StmtNode*> const& branch: n->bodies) {
                if (calls_no_return(branch)) {
                    return true;
                }
            }
            break;
        }
        case NodeKind::While: {
            While* n = cast<While>(stmt);
            if (no_return_call(n->test) || calls_no_return(n->body) || calls_no_return(n->orelse)) {
                return true;
            }
            break;
        }
        case NodeKind::Inline:
            if (calls_no_return(cast<Inline>(stmt)->body)) {
                return true;
            }
            break;
        case NodeKind::With:
            if (calls_no_return(cast<With>(stmt)->body)) {
                return true;
            }
            break;
        case NodeKind::Try: {
            Try* n = cast<Try>(stmt);
            if (calls_no_return(n->body) || calls_no_return(n->orelse) ||
                calls_no_return(n->finalbody)) {
                return true;
            }
            for (ExceptHandler const& handler: n->handlers) {
                if (calls_no_return(handler.body)) {
                    return true;
                }
            }
            break;
        }
        case NodeKind::Match: {
            for (MatchCase const& branch: cast<Match>(stmt)->cases) {
                if (no_return_call(optional_value(branch.guard)) || calls_no_return(branch.body)) {
                    return true;
                }
            }
            break;
        }
        default: break;
        }
    }
    return false;
}

// `pass`, `...` or a docstring: a stub, the missing return is not reported
static bool trivial_body(Array<StmtNode*> const& body) {
    for (StmtNode* stmt: body) {
        if (stmt->kind == NodeKind::Pass) {
            continue;
        }
        if (Expr* expr = cast<Expr>(stmt)) {
            if (expr->value != nullptr && expr->value->kind == NodeKind::Constant) {
                continue;
            }
        }
        return false;
    }
    return true;
}

// Analyse the body of a function, its arguments are bound
void SemanticAnalyser::functiondef_body(FunctionDef* n, Arrow* fun_type, TypeExpr* return_t, int depth) {
    // Infer return type from the body
    PopGuard ctx(semactx, SemaContext());
    PopGuard returns(return_types, Array<TypeExpr*>());
    PopGuard funtypes(function_types, fun_type);
    PopGuard loops(loop_depth, 0);
    PopGuard stars(except_star_depth, 0);

    CodeBlock block;
    block.kind  = CodeBlock::Function;
    block.async = n->async;
    block.node  = n;
    PopGuard blocks(code_blocks, block);

    // the parser saw a `yield` in the body: the annotation is what the function yields, even
    // before the first `yield` is analysed (a `return` before it is the StopIteration value)
    get_context().generator = n->generator;

    exec_body(n->body, depth);

    if (n->async && get_context().yield && current_block()->value_return != nullptr) {
        SEMA_ERROR(current_block()->value_return, SemaSyntaxError, "'return' with value in async generator");
    }

    // The end of the body is reachable: the function can return None
    // (every path returns, raises, loops forever, or calls a function that never returns)
    bool terminates = always_terminates(n->body) ||
                      (!get_context().yield && n->native == nullptr && calls_no_return(n->body));
    bool falls_through = !get_context().yield && n->native == nullptr && !terminates;

    // The return statements are checked against the annotation as they are found
    if (return_t != nullptr) {
        if (falls_through && !trivial_body(n->body) && !equal(return_t, None_t()) &&
            !n->body.empty()) {
            SEMA_ERROR(n,
                       TypeError,
                       fmt::format("TypeError: missing return statement in {} "
                                   "(declared to return `{}`)",
                                   str(n->name),
                                   str(return_t)));
        }
    }

    // without annotation: the type the returns agree on (a base class of them). When they do not
    // agree the type is unknown rather than a union: sema does not narrow (`if x is not None`),
    // the members of an inferred `int | None` would be reported at every use. `None` on its own
    // is the type None (`return None`); with another type the returns disagree
    if (return_t == nullptr) {
        Array<TypeExpr*> returned = return_types[return_types.size() - 1];
        if (falls_through && returned.size() > 0) {
            returned.push_back(None_t());
        }

        TypeExpr* unified = nullptr;
        bool      saw_none = false;
        bool      agrees   = true;
        for (TypeExpr* type: returned) {
            if (type == nullptr) {
                continue;
            }
            if (equal(type, None_t())) {
                saw_none = true;
                continue;
            }
            if (unified == nullptr) {
                // the first type, or a base class of the types so far
                unified = type;
                continue;
            }
            if (!compatible(type, unified) && !compatible(unified, type)) {
                unified = nullptr;
                agrees = false;
                break;
            }
        }
        // None and another type: the returns do not agree
        if (saw_none && unified != nullptr) {
            agrees = false;
        }
        if (!agrees) {
            unified = nullptr;
        } else if (saw_none && unified == nullptr) {
            unified = None_t();
        }

        if (returned.size() > 0) {
            fun_type->returns = unified;
        } else if (!get_context().yield) {
            fun_type->returns = None_t();
        }
    }

    n->type      = fun_type;
    n->generator = get_context().yield;
}

// The bodies deferred to the end of the module (see functiondef)
void SemanticAnalyser::deferred_functiondefs(int depth) {
    Array<FunctionDef*> pending = deferred_bodies;
    deferred_bodies.clear();

    for (FunctionDef* n: pending) {
        Arrow* fun_type = cast<Arrow>(n->type);

        PopGuard _(namespaces, str(n->name));
        PopGuard nested_stmt(nested, (StmtNode*)n);
        Scope    scope(bindings);
        PopGuard fscope(function_scopes, int(bindings.bindings.size()));
        PopGuard fscope_reported(scope_reported, Array<StringRef>());
        PopGuard fscope_open(scope_open_names, Array<StringRef>());
        PopGuard fdecl(scope_declarations, ScopeDeclarations());

        // the arguments with the types of the signature
        Array<StringRef> annotated;
        n->args.visit([&](ArgumentIter<false> const& iter) {
            if (iter.arg.annotation.has_value()) {
                annotated.push_back(iter.arg.arg);
            }
        });
        for (int i = 0; i < int(fun_type->names.size()) && i < fun_type->arg_count(); i++) {
            bindings.add(fun_type->names[i], nullptr, fun_type->args[i]);
            bindings.bindings[bindings.bindings.size() - 1].annotated = contains(annotated, fun_type->names[i]);
        }
        // the parameters annotated in the signature fix their type (see add_arguments)
        auto declared_guard = declared_parameters(annotated);
        // the parameters that did not fix the type of their name are the names of this scope
        auto open_guard = open_bindings_scope();
        (void)open_guard;

        functiondef_body(n, fun_type, fun_type->returns, depth);
    }
}

TypeExpr* SemanticAnalyser::functiondef(FunctionDef* n, int depth) {
    if (n->native != nullptr) {
        bindings.add(n->name, n, n->type);
        return n->type;
    }

    //
    // FIXME: need to change how arguments are added to the context
    // first all arguments that could be positional are added (posonly, regular, kwonly)
    // then varargs and kwargs are added last
    // 
    // Arguments are converted to positional whenever possible
    // so there is no overhead cost in using kw arguments
    // the overhead will come when varargs and kwargs are used
    //
    // Although, maybe we could convert them as well 
    // with more advanced tracing

    // if sema was already done on the function
    if (n->type && !eager) {
        kwinfo(semalog, "Send cached type {}", str(n->type));
        return n->type;
    }

    // a lowered comprehension assigning `y := ...` (`nonlocal y` binding the enclosing scope):
    // y is a local of the enclosing function
    if (block_kind() == CodeBlock::Function) {
        for (StmtNode* inner: n->body) {
            Nonlocal* decl = cast<Nonlocal>(inner);
            if (decl == nullptr || !decl->binds_enclosing) {
                continue;
            }
            int start = function_scopes.empty() ? 0 : function_scopes[function_scopes.size() - 1];
            for (Identifier const& name: decl->names) {
                bool local = false;
                for (int i = int(bindings.bindings.size()) - 1; i >= start && !local; i--) {
                    local = bindings.bindings[i].name == name;
                }
                if (!local) {
                    bindings.add(name, nullptr, nullptr);
                }
            }
        }
    }

    // Methods are inserted with their class namespace (Point.__init__),
    // functions nested inside functions are regular local names
    StmtNode* parent  = current_namespace();
    String    funname = (parent == nullptr || parent->kind == NodeKind::ClassDef)
                            ? generate_function_name(n)
                            : String(str(n->name));

    // lowered code: def f[T]() is stored in a temporary (`store_as`), `f` is not bound
    if (n->store_as != StringRef()) {
        funname = str(n->store_as);
    }

    PopGuard  _(namespaces, str(n->name));
    PopGuard  nested_stmt(nested, (StmtNode*)n);
    StmtNode* lst = nested_stmt.last(1, nullptr);

    check_unique_arguments(n->args, n);
    check_unique_type_params(n->type_params, n);
    // def f[T](x: T) in a class body: the annotations are evaluated by an annotation scope
    if (lst != nullptr && lst->kind == NodeKind::ClassDef && !n->type_params.empty()) {
        n->args.visit([&](ArgumentIter<false> const& iter) {
            if (iter.arg.annotation.has_value()) {
                check_class_annotation_scope(iter.arg.annotation.value());
            }
        });
        if (n->returns.has_value()) {
            check_class_annotation_scope(n->returns.value());
        }
    }

    // the annotations that are values: evaluated in the enclosing scope (their := bind its
    // names), in the annotation scope of a generic function
    auto value_annotations = [&]() {
        n->args.visit([&](ArgumentIter<false> const& iter) {
            if (iter.arg.annotation.has_value()) {
                ExprNode* annotation = iter.arg.annotation.value();
                Starred*  star       = iter.kind == ArgumentKind::VarArg ? cast<Starred>(annotation) : nullptr;
                value_annotation(star != nullptr ? star->value : annotation, n->type_params.empty(), depth);
            }
        });
        if (n->returns.has_value()) {
            value_annotation(n->returns.value(), n->type_params.empty(), depth);
        }
    };
    if (decorator_class != nullptr && lst != nullptr && lst->kind == NodeKind::ClassDef) {
        // a method: they see the names of the class body
        Scope class_scope(bindings);
        for (ClassDef::Attr const& attr: decorator_class->attributes) {
            bindings.add(attr.name, attr.stmt, attr.type);
        }
        value_annotations();
    } else {
        value_annotations();
    }

    // Insert the function into the global context
    // the arrow type is not created right away to prevent
    // circular typing
    bindings.add(funname, n, nullptr);

    Arrow* fun_type = nullptr;
    {
        // the body of a method does not see the names of the class body
        ClassDef* class_names = decorator_class;
        decorator_class       = nullptr;
        struct RestoreClass {
            ClassDef*& slot;
            ClassDef*  saved;
            ~RestoreClass() { slot = saved; }
        } restore_class{decorator_class, class_names};

        // Enter function context
        Scope scope(bindings);
        PopGuard fscope(function_scopes, int(bindings.bindings.size()));
        PopGuard fscope_reported(scope_reported, Array<StringRef>());
        PopGuard fscope_open(scope_open_names, Array<StringRef>());
        PopGuard fdecl(scope_declarations, ScopeDeclarations());
        // the parameters annotated in the signature of the function fix their type: the body
        // binds them again and the binding of the body is checked against the annotation
        Array<StringRef> declared;
        n->args.visit([&](ArgumentIter<false> const& iter) {
            if (iter.arg.annotation.has_value()) {
                declared.push_back(iter.arg.arg);
            }
        });
        auto declared_guard = declared_parameters(declared);
        // the parameters that did not fix the type of their name are the names of this scope
        auto open_guard = open_bindings_scope();
        (void)open_guard;

        // def f[T](x: T): the type parameters are names of the function scope, and each of them
        // is a type variable (the annotations of the parameters are resolved below)
        bind_type_params(n->type_params, n->param_types, n, depth);

        // lowered code: an annotation scope of a class body sees the names of the class body
        if (n->annotation_scope && class_names != nullptr) {
            for (ClassDef::Attr const& attr: class_names->attributes) {
                bindings.add(attr.name, attr.stmt, attr.type);
            }
        }

        // the annotations see the names of the enclosing scope, not the parameters
        AnnotationView view;
        view.params_start = int(bindings.bindings.size());
        view.cls          = class_names;
        view.type_params  = &n->type_params;
        AnnotationView* outer_view = annotation_view;

        // a method sees its class as `__class__` (zero argument super() uses it)
        if (lst != nullptr && lst->kind == NodeKind::ClassDef) {
            bindings.add(StringRef("__class__"), lst, Type_t());
        }

        // Create the function type from the arguments
        // this will also add the arguments to the context
        annotation_view    = &view;
        fun_type           = functiondef_arrow(n, lst, depth);
        annotation_view    = outer_view;
        TypeExpr* return_t = fun_type->returns;

        // Update the function type at the very end
        bindings.set_type(funname, fun_type);

        // Module level functions with a return annotation: the body is analysed at the end
        // of the module so it can use the functions and classes defined after it
        // (not the generic functions: their type parameters are only bound here)
        if (defer_bodies && lst == nullptr && function_scopes.size() == 1 && return_t != nullptr &&
            n->type_params.empty()) {
            n->type = fun_type;
            deferred_bodies.push_back(n);
        } else {
            functiondef_body(n, fun_type, return_t, depth);
        }
    }

    // Decorators are evaluated in the enclosing scope, they cannot see the arguments
    TypeExpr* decorated_t = check_decorators(n->decorator_list, fun_type, depth);

    // f = deco(f): the name is bound to what the decorator returns
    if (!transparent_decorators(n)) {
        bindings.set_type(funname, decorated_t);
    }
    return fun_type;
}

// @a @b def f: f = a(b(f)), the decorators are applied from the bottom.
// Each decorator must be callable with one argument accepting the decorated value
TypeExpr* SemanticAnalyser::check_decorators(Array<Decorator>& decorators, TypeExpr* value_t, int depth) {
    Array<TypeExpr*> types;
    {
        // in a class body: its names (@prop.setter)
        Scope body(bindings);
        if (decorator_class != nullptr) {
            for (ClassDef::Attr const& attr: decorator_class->attributes) {
                bindings.add(attr.name, attr.stmt, attr.type);
            }
        }
        for (auto& decorator: decorators) {
            types.push_back(exec(decorator.expr, depth));
        }
    }

    for (int i = int(decorators.size()) - 1; i >= 0; i--) {
        ExprNode* expr = decorators[i].expr;
        Arrow* deco_t = cast<Arrow>(types[i]);
        if (deco_t == nullptr) {
            value_t = nullptr;  // unknown or not a function (class, callable object)
            continue;
        }

        // @deco: the decorator takes the decorated value. @deco(args...): the factory is
        // applied to its arguments and returns the decorator applied here; its arguments are
        // checked where the factory's name is bound, what it returns is unknown here (sema does
        // not run the module), so the factory is not applied again
        //
        // `def deco(cls=None)` is a factory too: python applies it with the decorated value or
        // without it (`@deco` and `@deco(...)`), and what it returns is unknown here
        bool factory = cast<Call>(expr) != nullptr || !deco_t->defaults.empty();
        if (deco_t->arg_count() != 1 && !factory) {
            SEMA_ERROR(expr,
                       TypeError,
                       fmt::format("TypeError: {}() takes {} positional arguments but 1 was given",
                                   str(expr),
                                   deco_t->arg_count()),
                       "E-type-arity");
        } else if (!factory && value_t != nullptr && deco_t->args[0] != nullptr &&
                   !accepts(deco_t->args[0], value_t, depth)) {
            SEMA_ERROR(expr,
                       TypeError,
                       fmt::format("TypeError: decorator {} expects `{}`, got `{}`",
                                   str(expr),
                                   str(deco_t->args[0]),
                                   str(value_t)));
        }
        value_t = factory ? nullptr : deco_t->returns;
    }
    return value_t;
}

void SemanticAnalyser::record_attributes(ClassDef*               n,
                                         Array<StmtNode*> const& body,
                                         Array<StmtNode*>&       methods,
                                         FunctionDef**           ctor,
                                         int                     depth) {

    for (auto& stmt: n->body) {
        // Assignment
        ExprNode* target   = nullptr;
        TypeExpr* target_t = nullptr;

        ExprNode* value   = nullptr;
        TypeExpr* value_t = nullptr;
        // the statement is `x: Any = ...`: the attribute opts out of the "one name, one type" rule
        bool class_any = false;
        // the statement carries an annotation of its own (`x: int = 1`)
        bool annotated = false;

        switch (stmt->kind) {
        case NodeKind::FunctionDef: {
            // Look for special functions
            auto* fun = cast<FunctionDef>(stmt);
            n->insert_method(fun->name, fun, fun->type);

            // a `def` or a `class` of a block of the class body is a member of the class (the
            // conditional method definition), not a name of the body: it is pushed to `methods`
            // and executed by the methods loop (its arrow is computed there, `self` bound for it).
            // The `def` is not an attribute of the body, so the names of the body are not shadowed
            // by it and the instance call binds `self` for it
            methods.push_back(stmt);

            if (str(fun->name) == "__init__") {
                kwinfo(semalog, "Found ctor");
                ctor[0] = fun;
            }

            // the default values are evaluated by the class body (`def f(self, a=X)` with X a
            // name of the body), the method is analysed after it
            fun->args.visit([&](ArgumentIter<false> const& iter) {
                if (iter.value != nullptr) {
                    class_defaults[iter.value] = exec(iter.value, depth);
                }
            });

            // the next statements of the class body can use it (`x = staticmethod(f)`)
            bindings.add(fun->store_as != StringRef() ? fun->store_as : fun->name, fun, nullptr);
            continue;
        }
        case NodeKind::Assign: {
            auto* assn = cast<Assign>(stmt);
            target     = assn->targets[0];
            value      = assn->value;
            break;
        }
        case NodeKind::AnnAssign: {
            auto* ann = cast<AnnAssign>(stmt);
            target    = ann->target;
            value     = ann->value.fold(nullptr);
            if (!value_annotation(ann->annotation, true, depth)) {
                target_t = resolve_type(ann->annotation, depth);
                target_t = is_type(target_t, depth, LOC, false) ? target_t : nullptr;
            }
            // `x: Any` opts out of the rule: the attribute holds values of several types
            class_any   = annotation_is_any(ann->annotation);
            annotated   = !class_any;
            break;
        }
        case NodeKind::Pass: continue;

        // class Inner: a class attribute
        case NodeKind::ClassDef: {
            ClassDef* inner = cast<ClassDef>(stmt);
            exec(stmt, depth);
            n->insert_attribute(inner->name, stmt, Type_t());
            // a nested `class` of a block of the body is a member of the class (the conditional
            // class definition), not a name of the body: it is also a method of the class (its
            // stmt is the ClassDef, so the instance call does not bind `self` for it)
            methods.push_back(stmt);
            continue;
        }

        // the other statements run in the class body (docstrings, loops, conditions, imports,
        // type aliases, ...): the names they bind are attributes of the class. The type of an
        // attribute is the type the binding of the name carries (what `__enter__` returns, the
        // type of an imported name, the capture of a `match`); a binding that carries no type
        // sema knows (the target of a `for`, a module sema does not read) leaves the attribute
        // unknown
        default: {
            exec(stmt, depth);
            // the names the statement binds, the ones it unbinds (`del x`, at any depth of the
            // blocks of the statement: python has no block scope) and the `global` names
            Array<StringRef> names;
            Array<StringRef> globals;
            Array<StringRef> for_targets;
            Array<StringRef> unbound;
            collect_bound_targets(Array<StmtNode*>{stmt}, names, globals, for_targets, unbound);

            // `del x`: the attribute of the name is gone from the class, the next binding of it
            // is its first one sema knows (the class keeps `x`, python has no block scope)
            for (StringRef gone: unbound) {
                if (contains(globals, gone)) {
                    continue;
                }
                if (int id = n->get_attribute(gone); id >= 0 && !n->attributes[id].inherited) {
                    n->attributes[id].type      = nullptr;
                    n->attributes[id].annotated = false;
                }
            }
            // the names bound by the target of a `for` of the statement: their binding does not
            // fix the type of the name (see below)
            Set<StringRef> open_names;
            for (StringRef open: for_targets) {
                open_names.insert(open);
            }
            // the type sema knows for the names the statement binds: the binding entry of the
            // name holds the type the statement gave it (what `__enter__` returns, the type of
            // an imported name, the element type of an unpacking, the capture of a `match`)
            Dict<StringRef, TypeExpr*> types;
            for (StringRef bound: names) {
                if (BindingEntry const* entry = bindings.find(bound); entry != nullptr &&
                    !entry->type_param) {
                    types[bound] = entry->type;
                }
            }
            // the target of the binding of each name of the statement, looked up by name (the
            // related location of the report of the rule; nullptr for a name an import binds)
            Array<ExprNode*> candidates;
            collect_binding_target_nodes(stmt, candidates);
            Dict<StringRef, ExprNode*> by_name;
            for (ExprNode* candidate: candidates) {
                if (Name* name = cast<Name>(candidate); name != nullptr) {
                    by_name[name->id] = name;
                }
            }

            for (StringRef bound: names) {
                // `global x`: the name is the module variable, not an attribute of the class
                if (contains(globals, bound)) {
                    continue;
                }

                // the target of the binding of the name in the statement (nullptr: the name is
                // bound by an import, whose value is a node of the module read)
                ExprNode* target = nullptr;
                if (auto found = by_name.find(bound); found != by_name.end()) {
                    target = found->second;
                }
                // the body of a class with a metaclass: the values the body binds are the
                // members the metaclass makes, their type is unknown
                TypeExpr* type = nullptr;
                if (auto found = types.find(bound); found != types.end()) {
                    type = found->second;
                }
                if (has_metaclass(n)) {
                    type = nullptr;
                }
                // the target of a `for` is a binding of the name that does not fix its type (the
                // loop binds it again at every step, see add_name): like the parameter of a
                // function without annotation, the attribute of the name stays unknown until a
                // binding of it carries a type sema knows
                if (open_names.count(bound) != 0) {
                    type = nullptr;
                }
                // a function value (a lambda or a free function) bound in a block of the class
                // body is not a method: the instance call does not bind `self` for a
                // function-typed attribute whose stmt is not a FunctionDef (sema_call.cpp).
                // Leaving the attribute unknown avoids the false "missing 1 required positional
                // argument: 'self'" error that a typed Arrow attribute would cause.
                if (type != nullptr && type->kind == NodeKind::Arrow) {
                    type = nullptr;
                }

                // one name, one type: the attribute keeps the type of its first binding in the
                // class body, a later binding of another type is an error (see above)
                if (type != nullptr) {
                    check_one_attribute_type(n, bound, target, type, false, target);
                }

                if (n->get_attribute(bound) == -1) {
                    n->insert_attribute(bound, stmt, type);
                    // the target of the statement that gave the attribute its type: the related
                    // location of the report of the rule when the attribute is bound again
                    if (type != nullptr) {
                        mark_first_declaration(
                            bound, target != nullptr ? static_cast<Node*>(target) : static_cast<Node*>(stmt));
                    }
                } else {
                    // the attribute is already there: it keeps its type, the type of the binding
                    // of this statement is what the rest of the body sees
                    int id = n->get_attribute(bound);
                    if (type != nullptr && n->attributes[id].type != nullptr) {
                        type = n->attributes[id].type;
                    }
                }

                // the next statements of the class body see it (not the methods)
                bindings.add(bound, target, type);
            }
            continue;
        }
        }

        auto* name = cast<Name>(target);

        // Not a variable (a, b = ...; x.y = ...): it still runs, the names are attributes. The
        // type of an attribute is the type the unpacking gives it (a, b = 1, "s": a is an i32)
        if (name == nullptr) {
            TypeExpr* value_t = nullptr;
            if (value != nullptr) {
                value_t = exec(value, depth);
                bind_target(target, value, value_t, depth);
            }
            Array<StringRef> names;
            collect_target_names(target, names);
            for (StringRef bound: names) {
                TypeExpr* bound_t = nullptr;
                // the binding entry of the name: the type bind_target deduced for it (the
                // element type of the unpacking, a, b = 1, "s": a is an i32). The body of a
                // class with a metaclass binds the values the metaclass makes: unknown
                if (BindingEntry const* entry = bindings.find(bound); entry != nullptr &&
                    !entry->type_param && !has_metaclass(n)) {
                    bound_t = entry->type;
                }
                // a function value (a lambda or a free function) bound by unpacking is not a
                // method: the instance call does not bind `self` for a function-typed attribute
                // whose stmt is not a FunctionDef (sema_call.cpp). Leaving the attribute unknown
                // avoids the false "missing 1 required positional argument: 'self'" error.
                if (bound_t != nullptr && bound_t->kind == NodeKind::Arrow) {
                    bound_t = nullptr;
                }
                if (bound_t != nullptr) {
                    check_one_attribute_type(n, bound, target, bound_t, false, nullptr);
                }
                if (n->get_attribute(bound) == -1) {
                    n->insert_attribute(bound, stmt, bound_t);
                    if (bound_t != nullptr) {
                        mark_first_declaration(bound, stmt);
                    }
                }
                // the next statements of the class body see it
                bindings.add(bound, nullptr, bound_t);
            }
            continue;
        }

        // try to deduce type fo the value
        if (value != nullptr) {
            value_t = exec(value, depth);

            if (!is_type(value_t, depth, LOC)) {
                value_t = nullptr;
            }
            // the body of a class with a metaclass (an Enum): the metaclass makes the values the
            // body binds (`R = auto()` is a member of the enum, not an `auto`), they are unknown
            if (has_metaclass(n)) {
                value_t = nullptr;
            }
        }

        // one name, one type: the attribute keeps the type of its first binding in the class
        // body, a later binding of another type is an error (`Any` opts out). The check is on
        // the attribute of the class: the names of the body are not bound in its bindings
        if (!class_any) {
            check_one_attribute_type(n, name->id, value,
                                     target_t != nullptr ? target_t : value_t, annotated, name);
        }

        // if both types are available do a type check
        if (target_t != nullptr && value_t != nullptr) {
            typecheck(target, target_t, value, value_t, LOC);
        }

        // insert attribute using the annotation first. An `Any` annotation is the marker of the
        // rule, not a type sema knows: the attribute is stored as `Any`, so a later binding of
        // it is not reported (a `self.x = ...` of a method sees it)
        n->insert_attribute(name->id, stmt,
                            class_any ? cast<Name>(target)->type : target_t != nullptr ? target_t
                                                                                      : value_t);
        if (target_t != nullptr) {
            n->annotate_attribute(name->id);
        }
        // the target of the statement that gave the attribute its type: the related location of
        // the report of the rule when the attribute is bound again (a class body is not a scope
        // of the bindings: the first binding is looked up in the attributes of the class). The
        // record is kept only for the statement that gave the attribute its type: a later
        // binding does not move the first declaration of the name
        if (int first_id = n->get_attribute(name->id); first_id >= 0 &&
            !n->attributes[first_id].inherited && n->attributes[first_id].stmt == stmt) {
            mark_first_declaration(name->id, name);
        }
        // the statement of the attribute: the record the class looks up when it binds it again
        mark_first_declaration(name->id, stmt);
        // the next statements of the class body see it (not the methods)
        bindings.add(name->id, nullptr,
                     class_any ? cast<Name>(target)->type
                               : target_t != nullptr ? target_t : value_t);
    }
}

void SemanticAnalyser::record_ctor_attributes(ClassDef* n, FunctionDef* ctor, int depth) {
    if (ctor->args.args.empty()) {
        kwerror(semalog, "__init__ without self");
        return;
    }

    kwinfo(semalog, "Looking for attributes inside the ctor");
    auto self = ctor->args.args[0].arg;

    // we need the arguments in the scope so we can look them up. The types of the arguments
    // (`*args`: a list) become the types of the attributes (`self.args = args`): the arrow
    // must live as long as the class (a local arrow freed them on return)
    Arrow* arrow = n->new_object<Arrow>();

    Scope _(bindings);
    add_arguments(ctor->args, arrow, n, depth);

    for (auto* stmt: ctor->body) {
        ExprNode* attr_expr = nullptr;
        ExprNode* value     = nullptr;
        TypeExpr* type      = nullptr;
        bool      attr_annot = false;

        switch (stmt->kind) {
        case NodeKind::Assign: {
            auto* assn = cast<Assign>(stmt);
            attr_expr  = assn->targets[0];
            value      = assn->value;
            break;
        }
        case NodeKind::AnnAssign: {
            auto* ann = cast<AnnAssign>(stmt);
            attr_expr = ann->target;
            value     = ann->value.has_value() ? ann->value.value() : nullptr;
            // `self.x: Any` opts out of the rule: the attribute holds values of several types
            // (the marker is not a name of the program, it is not resolved)
            attr_annot = true;
            if (annotation_is_any(ann->annotation)) {
                type = ann->annotation;
            } else {
                type = resolve_type(ann->annotation, depth);
            }
            break;
        }
        default: break;
        }

        // if stmt is a comment
        if (attr_expr == nullptr) {
            continue;
        }

        if (attr_expr->kind != NodeKind::Attribute) {
            continue;
        }

        auto* attr = cast<Attribute>(attr_expr);
        auto* name = cast<Name>(attr->value);

        if (name == nullptr) {
            continue;
        }

        if (name->id != self) {
            continue;
        }

        //
        // TODO: think about this, sema will reexecute that
        // the type should be added else where because we are inside a function
        // and we are processing only a subset of statements
        //
        // TODO: maybe we should nto rely on `sema->exec(ctor, depth)`
        //
        // Try to guess the attribute type
        if (type == nullptr && value != nullptr) {
            type = exec(value, depth);

            if (!is_type(type, depth, LOC)) {
                type = nullptr;
            }
        }

        // one name, one type: the attribute keeps the type of its first binding, a later binding
        // of another type is an error (`Any` opts out). The attributes a method binds on `self`
        // are checked apart from the names of the class body: the method scope is dropped when
        // it returns, the class keeps the attribute (see check_method_attribute)
        check_method_attribute(n, attr->attr, value, type, attr_annot, attr_expr);
        // the statement that gave the attribute its type: the related location of the report
        // (the target of it, `self.x`, is the fallback when the attribute was not bound by this
        // statement: the record of the first declaration is looked up by the attribute name).
        // The record is kept only for the statement that gave the attribute its type: the
        // statements that bind the attribute again (the `self.x = ...` of a method) do not move
        // the first declaration of the name, the report keeps pointing at the class body
        if (int first_id = n->get_attribute(attr->attr); first_id >= 0 &&
            !n->attributes[first_id].inherited && n->attributes[first_id].stmt == stmt) {
            mark_first_declaration(attr->attr, attr_expr);
            mark_first_declaration(attr->attr, stmt);
        }
        // the marks of the first declaration of the attribute are dropped: the attribute keeps
        // the type of its first binding in the class, the statements that bind it again (the
        // `self.x = ...` of a method) are not the declaration of the name the report points at
        drop_first_declarations(attr->attr);

        n->insert_attribute(attr->attr, stmt, type);
    }
}

TypeExpr* SemanticAnalyser::classdef(ClassDef* n, int depth) {
    bool     in_class = block_kind() == CodeBlock::Class;
    PopGuard _(nested, n);
    PopGuard _n(namespaces, str(n->name));

    // a class is a new type
    // the type of a class is type
    // lowered code: class C[T] is stored in a temporary (`store_as`), `C` is not bound
    int   id      = bindings.add(n->store_as != StringRef() ? n->store_as : n->name, n, Type_t());
    Name* class_t = make_ref(n, str(n->name), Type_t());

    // class C[T]: the type parameters are visible from the bases and the body, not after the
    // class; each of them is a type variable
    check_unique_type_params(n->type_params, n);
    int first_param = bind_type_params(n->type_params, n->param_types, n, depth);
    struct HideParams {
        Bindings& bindings;
        int       first;
        int       count;
        ~HideParams() {
            for (int i = first; i < first + count && i < int(bindings.bindings.size()); i++) {
                bindings.bindings[i].name = StringRef();
            }
        }
    } hide_params{bindings, first_param, int(n->type_params.size())};
    if (in_class && !n->type_params.empty()) {
        for (ExprNode* base: n->bases) {
            check_class_annotation_scope(base);
        }
        for (Keyword const& kw: n->keywords) {
            check_class_annotation_scope(kw.value);
        }
    }

    // the attributes and methods of the bases are visible from the class,
    // they are looked up in the method resolution order
    for (auto* base: n->bases) {
        // an undefined base was already reported (class A(*bases) is allowed)
        exec_element(base, depth);
    }
    Array<ClassDef*> mro;
    if (!class_mro(n, mro)) {
        Array<String> names;
        for (ExprNode* base: n->bases) {
            names.push_back(str(base));
        }
        SEMA_ERROR(n,
                   TypeError,
                   fmt::format("TypeError: Cannot create a consistent method resolution order (MRO) "
                               "for bases {}",
                               join(", ", names)));
    }
    for (std::size_t i = 1; i < mro.size(); i++) {
        n->inherit(mro[i]);
    }
    // every class derives from object
    if (builtin_object != nullptr && builtin_object != n) {
        n->inherit(builtin_object);
    }

    //
    for (auto& kw: n->keywords) {
        exec(kw.value, depth);
    }

    Array<StmtNode*> methods;
    FunctionDef*     ctor = nullptr;

    // we insert methods as regular functions
    // this makes the structure flat and makes lookup O(1)
    // instead of possible O(n) if the method is netested n times

    String cls_namespace = join(".", namespaces);
    n->cls_namespace     = cls_namespace;

    // Do a first pass to look for special methods such as __init__
    // the attributes here are also static
    // the names of the class body are visible to the body, not to the methods
    CodeBlock block;
    block.kind          = CodeBlock::Class;
    block.node          = n;
    block.binding_start = int(bindings.bindings.size());
    PopGuard blocks(code_blocks, block);
    // global / nonlocal declarations of the class body
    PopGuard class_decls(scope_declarations, ScopeDeclarations());
    // a loop around the class cannot be left from its body
    PopGuard loops(loop_depth, 0);
    PopGuard stars(except_star_depth, 0);
    {
        Scope body(bindings);
        bindings.add(StringRef("__qualname__"), nullptr, make_ref(n, "str", Type_t()));
        bindings.add(StringRef("__module__"), nullptr, make_ref(n, "str", Type_t()));
        record_attributes(n, n->body, methods, &ctor, depth);
    }
    // -----------------------------

    // __new__(cls) -> Object
    // __init__(self: Object) -> None

    // get __init__ and do a pass to insert its attribute to the class
    if (ctor != nullptr) {
        // Traverse body to look for our attributes
        record_ctor_attributes(n, ctor, depth);
    }
    // -----------------------------
    bool has_init = false;
    bool has_new  = false;

    // Process the remaining methods; a `def` or a `class` of a block of the class body is a
    // member of the class (the conditional method definition), it is executed here too
    ClassDef* outer_class = decorator_class;
    for (auto& stmt: methods) {

        // a nested `class` of a block of the body: a member of the class, not a method (its
        // arrow is not a function type, `self` is not bound for it)
        if (stmt->kind == NodeKind::ClassDef) {
            ClassDef* inner = cast<ClassDef>(stmt);
            n->insert_method(inner->name, inner, nullptr);
            continue;
        }

        // fun_t is the arrow that is saved in the context populate self type
        auto* fun       = cast<FunctionDef>(stmt);
        decorator_class = n;
        auto* fun_t     = cast<Arrow>(exec(stmt, depth));
        decorator_class = outer_class;

        // For native, the type should be set by something else
        if (fun->native == nullptr && !is_staticmethod(fun) && !is_classmethod(fun)) {
            if (fun_t != nullptr && fun_t->arg_count() > 0) {
                fun_t->set_arg_type(0, class_t);
            }
        }

        // the method type is known now (it was not when the attributes were recorded)
        // a decorated method (@functools.cache, ...): what the decorator returns is unknown
        n->insert_method(fun->name, fun, transparent_decorators(fun) ? fun_t : nullptr);
    }

    // ----

    check_decorators(n->decorator_list, nullptr, depth);
    return Type_t();
}

TypeExpr* SemanticAnalyser::invalidstmt(InvalidStatement_t* n, int depth) {
    // ignore it, parser already showed this error
    return None_t();
}
#define EXCEPT_STAR_JUMP "'break', 'continue' and 'return' cannot appear in an except* block"

TypeExpr* SemanticAnalyser::returnstmt(Return* n, int depth) {
    // `return` is None, `return value` is the type of the value (nullptr when unknown)
    TypeExpr* return_t = None_t();
    if (n->value.has_value()) {
        return_t = exec(n->value.value(), depth);
    }

    if (block_kind() != CodeBlock::Function || return_types.size() == 0) {
        SEMA_ERROR(n, SemaSyntaxError, "'return' outside function");
        return return_t;
    }
    // `return value` in an async generator is an error (checked at the end of the function)
    if (n->value.has_value() && current_block()->value_return == nullptr) {
        current_block()->value_return = n;
    }
    if (except_star_depth[except_star_depth.size() - 1] > 0) {
        SEMA_ERROR(n, SemaSyntaxError, EXCEPT_STAR_JUMP);
    }

    // Check the returned value against the annotation of the enclosing function
    Arrow* fun_t = function_types[function_types.size() - 1];

    // the value must be what the annotation says (an i32 can be returned as a f64, not the reverse)
    //
    // In a generator the annotation says what the function *yields* (`-> T` means "yields T"):
    // the value of a `return` is the value of the StopIteration, nothing is known about it.
    // A generator is a generator whatever the body does: a `return` before the first `yield` is
    // one too (python runs it), so the parser's flag is used, not the yields seen so far
    if (fun_t != nullptr && fun_t->returns != nullptr && return_t != nullptr &&
        !get_context().generator && !compatible(fun_t->returns, return_t)) {
        SEMA_ERROR(n->value.fold(nullptr), TypeError, n->value.fold(nullptr), return_t, nullptr, fun_t->returns, LOC);
    }

    return_types[return_types.size() - 1].push_back(return_t);
    return return_t;
}
TypeExpr* SemanticAnalyser::deletestmt(Delete* n, int depth) {
    for (auto* target: n->targets) {
        if (!check_target(target, TargetUse::Delete)) {
            continue;
        }
        exec(target, depth);
        // del type: the name is unbound, the next lookup can find a builtin (or a NameError):
        // the name is unknown afterwards
        if (Name* name = cast<Name>(target)) {
            bindings.add(name->id, nullptr, nullptr);
        }
    }
    return nullptr;
}
// the operand rules of python's parser for an invalid target (defined below, next to
// invalid_target): the target side and the value side of the `=`
static bool is_target_operand(ExprNode* e);
static bool is_value_operand(ExprNode* e);

TypeExpr* SemanticAnalyser::assign(Assign* n, int depth) {
    // `f() = x`: python suggests `==` when an operand follows the `=` (`f() = 1 if c else 2`,
    // `f() = (lambda: 1)`). The value is tested as a whole: a parenthesized value is the same
    // expression (`(1 if c else 2)`), so it stays an operand. The value of a tuple is tested by
    // its first element (`f() = a if b else c, d` gets the suggestion, `f() = not a, b` does not)
    bool operand_value = n->value != nullptr && is_value_operand(n->value);
    if (TupleExpr* tuple = cast<TupleExpr>(n->value)) {
        operand_value = !tuple->elts.empty() && is_value_operand(tuple->elts[0]);
    }
    // only a single target: `x = f() = 1` is "cannot assign to function call"
    bool single        = n->targets.size() == 1;
    for (int i = 0; i < int(n->targets.size()); i++) {
        check_target(n->targets[i], TargetUse::Assign, operand_value && single);
    }
    auto* type = exec(n->value, depth);

    // a = b = value  => targets: [a, b]
    // a, b = value   => targets: [(a, b)]
    for (auto* target: n->targets) {
        bind_target(target, n->value, type, depth);
    }

    return type;
}

bool SemanticAnalyser::has_metaclass(ClassDef* cls, int depth) {
    if (cls == nullptr || depth > 32) {
        return false;
    }
    for (Keyword const& kw: cls->keywords) {
        if (str(kw.arg) == "metaclass") {
            return true;
        }
    }
    for (ExprNode* base: cls->bases) {
        ClassDef* base_cls = find_class(base);
        // the base of a class of an imported module (its nodes are shared) is a name of that
        // module, this analysis may not see it (`Flag(Enum)` of lib/enum.py): it may have one
        if (base_cls == nullptr && cls->shared) {
            return true;
        }
        if (base_cls != cls && has_metaclass(base_cls, depth + 1)) {
            return true;
        }
    }
    return false;
}
TypeExpr* SemanticAnalyser::augassign(AugAssign* n, int depth) {
    if (!check_target(n->target, TargetUse::AugAssign)) {
        exec(n->value, depth);
        return nullptr;
    }
    // Aug expects loading first then storing
    // LLVM needs to know that so we can get a loadable and writable address
    auto* expected_type = exec_with_ctx(ExprContext::LoadStore, n->target, depth);
    auto* type          = exec(n->value, depth);

    // Unknown types (unannotated arguments, unresolved names) cannot be checked
    if (expected_type == nullptr || type == nullptr) {
        return type;
    }

    // `Any` on one side: the value holds values of several types, the operation is not checked
    // (the result is `Any` too)
    if (type_is_any(expected_type) || type_is_any(type)) {
        return expected_type != nullptr ? expected_type : type;
    }

    // User defined types: a += b calls a.__iadd__(b), then falls back to a = a + b
    if (find_class(expected_type) != nullptr || find_class(type) != nullptr) {
        bool   found    = false;
        bool   accepted = false;
        String inplace  = binary_magic(n->op, false);
        if (!inplace.empty()) {
            inplace = "__i" + inplace.substr(2);
        }

        TypeExpr* result = operator_method(expected_type, inplace, type, found, accepted);
        if (!accepted) {
            result = operator_method(expected_type, binary_magic(n->op, false), type, found, accepted);
        }
        if (!accepted) {
            result = operator_method(type, binary_magic(n->op, true), expected_type, found, accepted);
        }
        if (!accepted) {
            // class I(int): the operators of the builtin base; a class sema cannot see through
            ClassDef* lhs_cls  = find_class(expected_type);
            ClassDef* rhs_cls  = find_class(type);
            TypeExpr* lhs_base = lhs_cls != nullptr ? builtin_base(lhs_cls) : nullptr;
            TypeExpr* rhs_base = rhs_cls != nullptr ? builtin_base(rhs_cls) : nullptr;
            if (lhs_base != nullptr || rhs_base != nullptr) {
                TypeExpr* l = lhs_base != nullptr ? lhs_base : expected_type;
                TypeExpr* r = rhs_base != nullptr ? rhs_base : type;
                if (find_class(l) == nullptr && find_class(r) == nullptr) {
                    if (TypeExpr* base_result = builtin_binop_type(n, n->op, l, r)) {
                        return base_result;
                    }
                    TypeExpr* stub_result = nullptr;
                    if (stub_binop(n, binary_magic(n->op, false), binary_magic(n->op, true), l, r, stub_result, depth)) {
                        return stub_result;
                    }
                }
            }
            if ((lhs_cls != nullptr && open_class(lhs_cls)) || (rhs_cls != nullptr && open_class(rhs_cls))) {
                return nullptr;
            }
            SEMA_ERROR(n, UnsupportedOperand, str(n->op), expected_type, type);
            return nullptr;
        }
        // the result is stored in the target
        if (result != nullptr) {
            typecheck(n->target, expected_type, n->value, result, LOC);
        }
        return result;
    }

    String signature = join("-", Array<String>{str(n->op), str(expected_type), str(type)});

    auto handler       = get_native_binary_operation(signature);
    n->native_operator = handler;

    // x += v is x = x + v: the operation must exist and its result fit in x
    TypeExpr* result = builtin_binop_type(n, n->op, expected_type, type);
    if (result == nullptr) {
        TypeExpr* stub_result = nullptr;
        // d |= pairs: the in-place method (dict.__ior__ takes any mapping or iterable of pairs)
        String inplace = binary_magic(n->op, false);
        if (!inplace.empty()) {
            inplace = "__i" + inplace.substr(2);
        }
        if (!inplace.empty() && stub_binop(n, inplace, String(), expected_type, type, stub_result, depth)) {
            return stub_result;
        }
        if (stub_binop(n, binary_magic(n->op, false), binary_magic(n->op, true), expected_type, type, stub_result, depth)) {
            return stub_result;
        }
        SEMA_ERROR(n, UnsupportedOperand, str(n->op), expected_type, type);
        return nullptr;
    }

    // x += v is x = x + v: the variable takes the type of the result (python ints grow: an i32
    // total adding i64 values), annotated or not: the annotation does not restrict it
    if (Name* name = cast<Name>(n->target)) {
        BindingEntry const* previous = scope_binding(name->id);
        if (previous != nullptr) {
            if (!compatible(expected_type, result)) {
                bindings.add(name->id, nullptr, nullptr);
            }
            return result;
        }
    }
    typecheck(n->target, expected_type, nullptr, result, LOC);
    return result;
}

//! Annotation takes priority over the deduced type
//! this enbles users to use annotation to debug
TypeExpr* SemanticAnalyser::annassign(AnnAssign* n, int depth) {
    check_target(n->target, TargetUse::AnnAssign);
    if (Name* name = cast<Name>(n->target)) {
        if (!scope_declarations.empty()) {
            ScopeDeclarations& decl = scope_declarations[scope_declarations.size() - 1];
            if (contains(decl.globals, name->id)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("annotated name '{}' can't be global", str(name->id)));
            } else if (contains(decl.nonlocals, name->id)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("annotated name '{}' can't be nonlocal", str(name->id)));
            }
            decl.annotated.push_back(name->id);
        }
    }
    // the target of an annotated statement is the declaration of the name: `x: i32 = 1` binds
    // the name `x` with the value `1`, and the report of the "one name, one type" rule points
    // at the target of the statement that gave the name its type (`x` of `x: i32 = 1`)
    if (Node* name_target = binding_target(n->target); name_target != nullptr) {
        if (Name* name = cast<Name>(name_target); name != nullptr) {
            mark_first_declaration(name->id, name_target);
        }
    }
    // the annotation of a local variable is never evaluated
    TypeExpr* constraint = nullptr;
    bool      ann_valid  = false;
    // `x: Any` opts out of the "one name, one type" rule: the annotation is the marker itself,
    // not a name of the program (it is not bound, `is_type` would report a NameError)
    bool any_annotation = annotation_is_any(n->annotation);
    if (any_annotation) {
        // the marker of the rule, whatever the annotation says (`Any`, `typing.Any`, `int | Any`)
        // the annotation is not resolved: `Any` is not a name of the program, resolving it
        // would report that it is not defined
        constraint = n->annotation;
        ann_valid  = true;
    } else if (!value_annotation(n->annotation, block_kind() != CodeBlock::Function, depth)) {
        bool old_unevaluated   = unevaluated_annotation;
        unevaluated_annotation = block_kind() == CodeBlock::Function;
        constraint             = resolve_type(n->annotation, depth);
        unevaluated_annotation = old_unevaluated;
        ann_valid              = constraint != nullptr && is_type(constraint, depth, LOC, false);
    }

    ExprNode* value   = n->value.fold(nullptr);
    TypeExpr* value_t = exec<TypeExpr*>(n->value, depth).fold(nullptr);

    if (value != nullptr) {
        if (value_t == nullptr) {
            // FIXME could not find type for value
        } else if (!is_type(value_t, depth, LOC)) {
            value_t = nullptr;
        }
    }

    // an annotation that is not a type (an unknown name, reported) is not used
    if (!ann_valid) {
        constraint = nullptr;
    }

    if (constraint != nullptr && value_t != nullptr && !any_annotation) {
        // if we were able to deduce a type from the expression
        // make sure it matches the annotation constraint
        typecheck(n->target,   // a
                  constraint,  // int
                  value,       // 1
                  value_t,     // int
                  LOC);
    }

    if (value_t != nullptr && !ann_valid) {
        constraint = value_t;
        kwinfo(semalog,
               "Could fix annotation here was {} should be {}",
               str(n->annotation),
               str(value_t));

        // FIX annotation
        if (false) {
            n->annotation = value_t;
        }
    }

    if (n->target->kind == NodeKind::Name) {
        bool old_annotated = binding_annotated;
        // the binding comes from an annotation of its own statement: the name is redeclared by
        // it, whatever the annotation resolved to (`x: int = 0` then `x = "s"` is a value of
        // another type assigned to the name, `x: int = 0` then `x: str = "s"` redeclares it)
        binding_annotated = true;
        // an `Any` annotation is not a type sema knows: the name is bound with the marker itself,
        // the next bindings of it are not checked (type_is_any opts them out)
        add_name(n->target, value, any_annotation ? n->annotation : constraint);
        binding_annotated = old_annotated;
        // the annotation of the name is a binding sema knows: the next binding of the name is
        // checked against it (a binding whose type sema could not compute does not fix the type
        // of the name, see add_name)
        if (constraint != nullptr || any_annotation) {
            if (Name* target_name = cast<Name>(n->target)) {
                mark_type_known(target_name->id);
            }
        }
        // the marker of the rule is written in the binding of the name: a later binding of it is
        // not checked against it (type_is_any opts them out)
        if (any_annotation && !bindings.bindings.empty() &&
            bindings.bindings[bindings.bindings.size() - 1].name == cast<Name>(n->target)->id) {
            bindings.bindings[bindings.bindings.size() - 1].type = n->annotation;
        }
    } else if (n->target->kind == NodeKind::Attribute) {
        // if it is an attribute make sure to update its type
        // `x: Any` opts out of the rule: the attribute holds values of several types
        auto* attr_t = attribute_assign(cast<Attribute>(n->target), depth,
                                        any_annotation ? n->annotation : constraint);

        // if attr has no type it will be added
        // if attr has a type then we need to check that the assignment type
        // matches
        typecheck(n->target, attr_t, nullptr, constraint, LOC);
    }

    return constraint;
}
// `async for` / `async with` need an async function
void SemanticAnalyser::check_async_statement(StmtNode* n, const char* what) {
    if (block_kind() != CodeBlock::Function || !current_block()->async) {
        SEMA_ERROR(n, SemaSyntaxError, fmt::format("{} outside async function", what));
    }
}

TypeExpr* SemanticAnalyser::forstmt(For* n, int depth) {
    if (n->async) {
        check_async_statement(n, "'async for'");
    }
    check_target(n->target, TargetUse::Store);

    // This assume a function call
    // type could be an object with a __iter__ + __next__
    auto* iter_t = exec(n->iter, depth);

    // The target receives the elements of the iterable. The target of a `for` is a binding of
    // the name: it does not fix the type of the name (the loop binds it again at every step),
    // the next binding of it is its first one sema knows
    bool old_for_target = binding_for_target;
    binding_for_target  = true;
    bind_target(n->target, nullptr, iterated_type(n->iter, iter_t, depth), depth);
    binding_for_target = old_for_target;

    loop_depth[loop_depth.size() - 1] += 1;
    auto return_t1 = exec<TypeExpr*>(n->body, depth);
    loop_depth[loop_depth.size() - 1] -= 1;

    // the else clause is not part of the loop
    auto return_t2 = exec<TypeExpr*>(n->orelse, depth);

    return oneof(return_t1);
}
TypeExpr* SemanticAnalyser::whilestmt(While* n, int depth) {
    exec(n->test, depth);

    loop_depth[loop_depth.size() - 1] += 1;
    exec<TypeExpr*>(n->body, depth);
    loop_depth[loop_depth.size() - 1] -= 1;

    auto types = exec<TypeExpr*>(n->orelse, depth);
    return oneof(types);
}
// `if TYPE_CHECKING:` / `if typing.TYPE_CHECKING:` (false when the program runs)
static bool type_checking_test(ExprNode* test) {
    if (Name* name = cast<Name>(test)) {
        return str(name->id) == "TYPE_CHECKING";
    }
    if (Attribute* attr = cast<Attribute>(test)) {
        return str(attr->attr) == "TYPE_CHECKING";
    }
    return false;
}

TypeExpr* SemanticAnalyser::ifstmt(If* n, int depth) {
    exec(n->test, depth);
    // the imports of a TYPE_CHECKING block are for the type checkers, python never runs them
    bool checking = type_checking_test(n->test);
    type_checking_only += int(checking);
    auto types = exec<TypeExpr*>(n->body, depth);
    type_checking_only -= int(checking);

    for (int i = 0; i < n->tests.size(); i++) {
        exec(n->tests[i], depth);
        exec<TypeExpr*>(n->bodies[i], depth);
    }

    // the `else` of the chain: the branches are two bindings of the same name of the same
    // scope, the "one name, one type" rule checks the second one against the first (there is no
    // implicit join of the branches to a union). An `elif` is an `If` of its own, walked the
    // same way
    for (StmtNode* stmt: n->orelse) {
        exec(stmt, depth);
    }

    return oneof(types);
}
TypeExpr* SemanticAnalyser::with(With* n, int depth) {
    if (n->async) {
        check_async_statement(n, "'async with'");
    }
    for (auto& item: n->items) {
        if (item.optional_vars.has_value()) {
            check_target(item.optional_vars.value(), TargetUse::Store);
        }
        auto* type = exec(item.context_expr, depth);

        // async with: __aenter__ / __aexit__
        const char* enter_name = n->async ? "__aenter__" : "__enter__";
        const char* exit_name  = n->async ? "__aexit__" : "__exit__";

        // user classes must implement the protocol: __enter__(self), __exit__(self, type, value, tb)
        ClassDef* ctx_cls = find_class(type);
        if (ctx_cls != nullptr && !open_class(ctx_cls)) {
            ClassDef*    cls   = ctx_cls;
            FunctionDef* enter = nullptr;
            FunctionDef* exit  = nullptr;
            ClassDef*    owner = nullptr;
            std::tie(owner, enter) = find_method(type, enter_name, depth);
            std::tie(owner, exit)  = find_method(type, exit_name, depth);
            bool stored = attribute_may_exist(ctx_cls, StringRef(enter_name)) ||
                          attribute_may_exist(ctx_cls, StringRef(exit_name));

            if ((enter == nullptr || exit == nullptr) && !stored) {
                SEMA_ERROR(n,
                           TypeError,
                           fmt::format("TypeError: '{}' object does not support the {}context "
                                       "manager protocol",
                                       str(cls->name),
                                       n->async ? "asynchronous " : ""));
            } else if (Arrow* exit_t = exit != nullptr ? cast<Arrow>(exit->type) : nullptr) {
                if (exit_t->arg_count() != 4 && !exit->args.vararg.has_value()) {
                    SEMA_ERROR(n,
                               TypeError,
                               fmt::format("TypeError: {}.{}() takes {} positional "
                                           "arguments but 4 were given",
                                           str(cls->name),
                                           exit_name,
                                           exit_t->arg_count()));
                }
            }
        }

        if (item.optional_vars.has_value()) {
            // `with ctx as var`: var receives the result of ctx.__enter__()
            // (await ctx.__aenter__() for async with)
            TypeExpr*    var_t = ctx_cls != nullptr ? nullptr : type;
            ClassDef*    cls   = nullptr;
            FunctionDef* enter = nullptr;

            if (type != nullptr) {
                std::tie(cls, enter) = find_method(type, enter_name, depth);
                if (enter != nullptr && enter->type != nullptr) {
                    var_t = enter->type->returns;
                }
            }
            if (n->async) {
                var_t = nullptr;
            }

            bind_target(item.optional_vars.value(), nullptr, var_t, depth);
        }
    }

    auto types = exec<TypeExpr*>(n->body, depth);
    return oneof(types);
}
TypeExpr* SemanticAnalyser::raise(Raise* n, int depth) {
    // TODO:
    exec<TypeExpr*>(n->exc, depth);
    exec<TypeExpr*>(n->cause, depth);
    return nullptr;
}
TypeExpr* SemanticAnalyser::trystmt(Try* n, int depth) {

    Array<TypeExpr*> return_t1;
    Array<TypeExpr*> return_t2;
    Array<TypeExpr*> return_t3;
    Array<TypeExpr*> return_t4;

    return_t1 = exec<TypeExpr*>(n->body, depth);

    // the names assigned in a handler are names of the function (python has no block scope)
    for (ExceptHandler& handler: n->handlers) {
        TypeExpr* exception_type = nullptr;

        // except E: / except (E1, E2): the handler names classes
        if (handler.type.has_value()) {
            exception_type = handler.type.value();

            Array<ExprNode*> classes;
            if (TupleExpr* tuple = cast<TupleExpr>(exception_type)) {
                classes        = tuple->elts;
                exception_type = nullptr;  // one of the classes
            } else {
                classes.push_back(exception_type);
            }

            for (ExprNode* cls: classes) {
                TypeExpr* type = exec(cls, depth);
                if (type != nullptr) {
                    typecheck(cls, type, nullptr, Type_t(), LOC);
                }
            }
        }

        // except E as e: e is an instance of E
        // except* E as e: e is an exception group holding instances of E
        int handler_binding = -1;
        if (handler.name.has_value()) {
            handler_binding = int(bindings.bindings.size());
            bindings.add(handler.name.value(), nullptr, n->is_star ? nullptr : exception_type);
        }

        // `e` is deleted at the end of the handler, the other names stay
        auto unbind = [&]() {
            if (handler_binding >= 0 && handler_binding < int(bindings.bindings.size()) &&
                bindings.bindings[handler_binding].name == handler.name.value()) {
                bindings.bindings[handler_binding].name = StringRef();
            }
        };

        if (n->is_star) {
            // a loop around the try cannot be broken from the handler
            PopGuard loops(loop_depth, 0);
            except_star_depth[except_star_depth.size() - 1] += 1;
            return_t2 = exec<TypeExpr*>(handler.body, depth);
            except_star_depth[except_star_depth.size() - 1] -= 1;
        } else {
            return_t2 = exec<TypeExpr*>(handler.body, depth);
        }
        unbind();
    }

    return_t3 = exec<TypeExpr*>(n->orelse, depth);
    return_t4 = exec<TypeExpr*>(n->finalbody, depth);

    // TODO:
    return oneof(return_t1);
}
TypeExpr* SemanticAnalyser::assertstmt(Assert* n, int depth) {
    // TODO:
    // we need to build the AssertionError exception
    exec(n->test, depth);
    exec<TypeExpr*>(n->msg, depth + 1);
    return nullptr;
}

// `global x` is valid even when x is not defined yet (it can be assigned afterwards),
// reading an undefined name is reported where it is used
// `global x` / `nonlocal x` must come before the uses of x in the function
void SemanticAnalyser::check_declared_before_use(StmtNode* n, StringRef name, const char* kind) {
    if (scope_declarations.empty()) {
        return;
    }
    ScopeDeclarations const& decl = scope_declarations[scope_declarations.size() - 1];
    if (contains(decl.assigned, name)) {
        SEMA_ERROR(n,
                   SemaSyntaxError,
                   fmt::format("name '{}' is assigned to before {} declaration", str(name), kind));
    } else if (contains(decl.used, name)) {
        SEMA_ERROR(n,
                   SemaSyntaxError,
                   fmt::format("name '{}' is used prior to {} declaration", str(name), kind));
    }
}

static bool is_parameter(Arguments const& args, StringRef name) {
    for (Array<Arg> const* group: {&args.posonlyargs, &args.args, &args.kwonlyargs}) {
        for (Arg const& arg: *group) {
            if (arg.arg == name) {
                return true;
            }
        }
    }
    return (args.vararg.has_value() && args.vararg.value().arg == name) ||
           (args.kwarg.has_value() && args.kwarg.value().arg == name);
}

// The name python gives to an expression in its SyntaxErrors (_PyPegen_get_expr_name)
static const char* expr_name(ExprNode* e) {
    switch (e->kind) {
    case NodeKind::Attribute: return "attribute";
    case NodeKind::Subscript: return "subscript";
    case NodeKind::Starred: return "starred";
    case NodeKind::Name: return "name";
    case NodeKind::ListExpr: return "list";
    case NodeKind::TupleExpr: return "tuple";
    case NodeKind::Lambda: return "lambda";
    case NodeKind::Call: return "function call";
    case NodeKind::BoolOp:
    case NodeKind::BinOp:
    case NodeKind::UnaryOp: return "expression";
    case NodeKind::GeneratorExp: return "generator expression";
    case NodeKind::Yield:
    case NodeKind::YieldFrom: return "yield expression";
    case NodeKind::Await: return "await expression";
    case NodeKind::ListComp: return "list comprehension";
    case NodeKind::SetComp: return "set comprehension";
    case NodeKind::DictComp: return "dict comprehension";
    case NodeKind::DictExpr: return "dict literal";
    case NodeKind::SetExpr: return "set display";
    case NodeKind::JoinedStr:
    case NodeKind::FormattedValue: return "f-string expression";
    case NodeKind::Compare: return "comparison";
    case NodeKind::IfExp: return "conditional expression";
    case NodeKind::NamedExpr: return "named expression";
    case NodeKind::Constant: {
        Constant* cst = cast<Constant>(e);
        if (cst->value.is_type<_None>()) {
            return "None";
        }
        if (cst->value.is_type<bool>()) {
            return cst->value.as<bool>() ? "True" : "False";
        }
        if (cst->value.is_type<_Ellipsis>()) {
            return "ellipsis";
        }
        return "literal";
    }
    default: return "expression";
    }
}

// python's parser names the invalid target with "here. Maybe you meant '==' instead of '='?"
// when the target is an operand (a `bitwise_or`) followed by `=` and another operand. The two
// sides of the `=` follow two different rules, because the target is parsed as a `star_target`
// and the value as a `bitwise_or`:
//   - as a target the expression is an operand only when it is an atom: a parenthesized one
//     (`(a < b) = 1`), a name, a call, a display, a literal; an unparenthesized Compare /
//     BoolOp / IfExp / Lambda / NamedExpr / Yield / YieldFrom / Starred is not one
//     (`a if b else c = 1` has no suggestion)
//   - as a value the expression only has to *start* with one: `f() = a and b`, `f() = a < b`,
//     `f() = 1 if c else 2` get the suggestion, `f() = not a`, `f() = *a`, `f() = yield`,
//     `f() = lambda: 1` and `f() = x := 1` do not
// `cast` is a checked cast (nodes.h): it returns nullptr when the node is not a `T`, so every
// case tests its own `kind` before casting.

// is the expression an operand as a target (`star_target`)?
static bool is_target_operand(ExprNode* e) {
    switch (e->kind) {
    case NodeKind::Compare:
    case NodeKind::BoolOp:
    case NodeKind::IfExp:
    case NodeKind::Starred:
    case NodeKind::Yield:
    case NodeKind::YieldFrom:
    case NodeKind::Lambda:
    case NodeKind::NamedExpr:
    case NodeKind::GeneratorExp: return e->parenthesized;
    case NodeKind::UnaryOp: return e->parenthesized || cast<UnaryOp>(e)->op != UnaryOperator::Not;
    case NodeKind::Constant: {  // `None`, `True` and `False`: `(None) = 1` gets the suggestion,
                                // `None = 1` does not (the parser marks the group, not the
                                // keyword)
        Constant* cst = cast<Constant>(e);
        return cst->value.is_type<_None>() || cst->value.is_type<bool>() ? e->parenthesized : true;
    }
    default: return true;  // the atoms: a name, an attribute, a subscript, a call, an await,
                           // a display, a literal, an f-string, `...`
    }
}

// is the expression an operand as a value (`bitwise_or`)?
static bool is_value_operand(ExprNode* e) {
    if (e->parenthesized) {
        return true;  // `(a if b else c)`, `(lambda: 1)`, `(yield)`, `(x := 1)`, `(not x)`
    }
    switch (e->kind) {
    case NodeKind::Lambda:
    case NodeKind::Starred:
    case NodeKind::Yield:
    case NodeKind::YieldFrom:
    case NodeKind::NamedExpr: return false;
    case NodeKind::UnaryOp: return cast<UnaryOp>(e)->op != UnaryOperator::Not;
    case NodeKind::Compare: return is_value_operand(cast<Compare>(e)->left);
    case NodeKind::BoolOp: {
        Array<ExprNode*> const& values = cast<BoolOp>(e)->values;
        return values.empty() || is_value_operand(values[0]);
    }
    case NodeKind::IfExp: return is_value_operand(cast<IfExp>(e)->body);
    default: return true;  // the atoms, and `None` / `True` / `False` are atoms here too
    }
}

// The first target python rejects in a target (nullptr: valid)
static ExprNode* invalid_target(ExprNode* target, bool del) {
    switch (target->kind) {
    case NodeKind::Name:
    case NodeKind::Attribute:
    case NodeKind::Subscript: return nullptr;
    case NodeKind::Starred: return del ? target : invalid_target(cast<Starred>(target)->value, del);
    case NodeKind::TupleExpr:
    case NodeKind::ListExpr: {
        Array<ExprNode*>& elts = target->kind == NodeKind::TupleExpr ? cast<TupleExpr>(target)->elts
                                                                     : cast<ListExpr>(target)->elts;
        for (ExprNode* elt: elts) {
            if (ExprNode* invalid = invalid_target(elt, del)) {
                return invalid;
            }
        }
        return nullptr;
    }
    default: return target;
    }
}

// starred targets: `*a = x` and `a, *b, *c = x` (the compiler of python reports them)
static const char* starred_target_error(ExprNode* target, bool top) {
    if (target->kind == NodeKind::Starred) {
        return top ? "starred assignment target must be in a list or tuple" : nullptr;
    }
    if (target->kind != NodeKind::TupleExpr && target->kind != NodeKind::ListExpr) {
        return nullptr;
    }
    Array<ExprNode*>& elts = target->kind == NodeKind::TupleExpr ? cast<TupleExpr>(target)->elts
                                                                 : cast<ListExpr>(target)->elts;
    int starred = 0;
    for (ExprNode* elt: elts) {
        ExprNode* inner = elt;
        if (elt->kind == NodeKind::Starred) {
            starred += 1;
            inner = cast<Starred>(elt)->value;
        }
        if (const char* error = starred_target_error(inner, false)) {
            return error;
        }
    }
    return starred > 1 ? "multiple starred expressions in assignment" : nullptr;
}

bool SemanticAnalyser::check_target(ExprNode* target, TargetUse use, bool last) {
    switch (use) {
    case TargetUse::AugAssign:
        if (in(target->kind, NodeKind::Name, NodeKind::Attribute, NodeKind::Subscript)) {
            return true;
        }
        SEMA_ERROR(target,
                   SemaSyntaxError,
                   fmt::format("'{}' is an illegal expression for augmented assignment", expr_name(target)));
        return false;

    case TargetUse::AnnAssign:
        if (in(target->kind, NodeKind::Name, NodeKind::Attribute, NodeKind::Subscript)) {
            return true;
        }
        if (target->kind == NodeKind::TupleExpr || target->kind == NodeKind::ListExpr) {
            SEMA_ERROR(target,
                       SemaSyntaxError,
                       fmt::format("only single target (not {}) can be annotated",
                                   target->kind == NodeKind::TupleExpr ? "tuple" : "list"));
        } else {
            SEMA_ERROR(target, SemaSyntaxError, "illegal target for annotation");
        }
        return false;

    case TargetUse::Delete:
        if (ExprNode* invalid = invalid_target(target, true)) {
            SEMA_ERROR(invalid, SemaSyntaxError, fmt::format("cannot delete {}", expr_name(invalid)));
            return false;
        }
        return true;

    case TargetUse::Assign:
    case TargetUse::Store: break;
    }

    if (ExprNode* invalid = invalid_target(target, false)) {
        // python's parser suggests `==` for an `operand` followed by `=` and another operand
        // (`f() = 1`, `f() = 1 if c else 2`, `(a if b else c) = 1`). The AST does not keep the
        // parentheses of a target list, so the suggestion needs the invalid target to be the
        // whole target or the last element of a tuple target: `f(), g() = x` gets one (python
        // does), `(f(), g()) = x` and `(a, f()) = x` get none (python does too)
        bool operand_last = invalid == target;
        if (TupleExpr* tuple = cast<TupleExpr>(target)) {
            operand_last = !tuple->elts.empty() && tuple->elts[tuple->elts.size() - 1] == invalid;
        }
        // `x = yield = 1` (python's parser has a rule for it), `x = (yield) = 1` and
        // `f() = *a = 1` are the usual "cannot assign to ..."
        if ((invalid->kind == NodeKind::Yield || invalid->kind == NodeKind::YieldFrom) &&
            !invalid->parenthesized) {
            SEMA_ERROR(invalid, SemaSyntaxError, "assignment to yield expression not possible");
        } else if (use == TargetUse::Assign && last && operand_last && is_target_operand(invalid)) {
            SEMA_ERROR(invalid,
                       SemaSyntaxError,
                       fmt::format("cannot assign to {} here. Maybe you meant '==' instead of '='?",
                                   expr_name(invalid)));
        } else {
            SEMA_ERROR(invalid, SemaSyntaxError, fmt::format("cannot assign to {}", expr_name(invalid)));
        }
        return false;
    }
    if (const char* error = starred_target_error(target, true)) {
        SEMA_ERROR(target, SemaSyntaxError, error);
        return false;
    }
    return true;
}

void SemanticAnalyser::check_unique_arguments(Arguments const& args, Node* n) {
    Array<StringRef> names;
    auto add = [&](Arg const& arg) {
        if (contains(names, arg.arg)) {
            SEMA_ERROR(n,
                       SemaSyntaxError,
                       fmt::format("duplicate argument '{}' in function definition", str(arg.arg)));
        }
        names.push_back(arg.arg);
    };
    for (Arg const& arg: args.posonlyargs) {
        add(arg);
    }
    for (Arg const& arg: args.args) {
        add(arg);
    }
    if (args.vararg.has_value()) {
        add(args.vararg.value());
    }
    for (Arg const& arg: args.kwonlyargs) {
        add(arg);
    }
    if (args.kwarg.has_value()) {
        add(args.kwarg.value());
    }
}

void SemanticAnalyser::check_unique_type_params(Array<TypeParam> const& params, Node* n) {
    Array<StringRef> names;
    for (TypeParam const& param: params) {
        if (contains(names, param.name)) {
            SEMA_ERROR(n, SemaSyntaxError, fmt::format("duplicate type parameter '{}'", str(param.name)));
        }
        names.push_back(param.name);
    }
}

// (x := value): x is a name, a comprehension binds it in the enclosing function
void SemanticAnalyser::check_namedexpr(NamedExpr* n) {
    Name* target = cast<Name>(n->target);
    if (target == nullptr) {
        SEMA_ERROR(n,
                   SemaSyntaxError,
                   fmt::format("cannot use assignment expressions with {}", expr_name(n->target)));
        return;
    }
    CodeBlock* block = current_block();
    if (block != nullptr && block->iter_expr > 0) {
        SEMA_ERROR(n, SemaSyntaxError, "assignment expression cannot be used in a comprehension iterable expression");
        return;
    }
    for (int i = int(code_blocks.size()) - 1; i >= 0; i--) {
        CodeBlock const& outer = code_blocks[i];
        if (outer.kind == CodeBlock::Comprehension || outer.kind == CodeBlock::GeneratorExp) {
            if (contains(outer.targets, target->id)) {
                SEMA_ERROR(n,
                           SemaSyntaxError,
                           fmt::format("assignment expression cannot rebind comprehension iteration variable '{}'",
                                       str(target->id)));
                return;
            }
            continue;
        }
        if (outer.kind == CodeBlock::Class && i + 1 < int(code_blocks.size())) {
            SEMA_ERROR(n,
                       SemaSyntaxError,
                       "assignment expression within a comprehension cannot be used in a class body");
        }
        return;
    }
}

TypeExpr* SemanticAnalyser::global(Global* n, int depth) {
    // module level `global x` does nothing
    if (!scope_declarations.empty()) {
        FunctionDef* fun = block_kind() == CodeBlock::Function ? cast<FunctionDef>(current_block()->node) : nullptr;
        ScopeDeclarations& decl = scope_declarations[scope_declarations.size() - 1];
        for (auto& name: n->names) {
            if (fun != nullptr && is_parameter(fun->args, name)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("name '{}' is parameter and global", str(name)));
                continue;
            }
            if (contains(decl.nonlocals, name)) {
                // python reports the first declaration of the name
                SEMA_ERROR(decl.directive(name, n), SemaSyntaxError, fmt::format("name '{}' is nonlocal and global", str(name)));
                continue;
            }
            if (contains(decl.annotated, name)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("annotated name '{}' can't be global", str(name)));
                continue;
            }
            check_declared_before_use(n, name, "global");
            decl.globals.push_back(name);
            decl.directives.push_back(n);
        }
    }
    return nullptr;
}

// the end of the bindings `nonlocal` can see: the enclosing functions, not the current one
// (or, in a class body, the function enclosing the class)
int SemanticAnalyser::nonlocal_end() const {
    if (block_kind() == CodeBlock::Class) {
        return code_blocks[code_blocks.size() - 1].binding_start;
    }
    return function_scopes[function_scopes.size() - 1];
}

// type X[T] = value: the value is evaluated lazily (it can reference names defined later, a
// name unknown here is not an error), with the type parameters in scope
TypeExpr* SemanticAnalyser::typealias(TypeAlias* n, int depth) {
    check_unique_type_params(n->type_params, n);
    if (block_kind() == CodeBlock::Class) {
        check_class_annotation_scope(n->value);
    }
    // the value can reference the alias (type Nested = tuple[int, Nested])
    bindings.add(n->name, nullptr, nullptr);
    {
        Scope scope(bindings);
        bind_type_params(n->type_params, n->param_types, n, depth);
        lazy_values += 1;
        exec(n->value, depth);
        lazy_values -= 1;
    }
    return nullptr;
}

int SemanticAnalyser::bind_type_params(Array<TypeParam> const& params,
                                       Array<TypeVarType*>& cache,
                                       StmtNode*            def,
                                       int                  depth) {
    int first = int(bindings.bindings.size());
    cache.resize(params.size(), nullptr);
    for (std::size_t i = 0; i < params.size(); i++) {
        TypeParam const& param = params[i];
        // one type variable per parameter, made once and kept on the definition (`T` of
        // `def f[T]` is this node, wherever the annotation names it). The parameter is bound to
        // it: an annotation that names `T` resolves to the variable (resolve_type), and `T` used
        // as a value (`def inner(): return T`) is still a name, not a NameError.
        // `*Ts` and `**P` are not modelled: their name is bound to an unknown type
        if (param.kind == TypeParam::TypeVar && cache[i] == nullptr) {
            cache[i]       = def->new_object<TypeVarType>();
            cache[i]->name = param.name;
            cache[i]->def  = def;
        }
        int param_id = bindings.add(param.name, nullptr, cache[i]);
        bindings.bindings[param_id].type_param = true;
    }
    // the bounds are evaluated lazily, they see the type parameters
    for (TypeParam const& param: params) {
        if (param.bound == nullptr) {
            continue;
        }
        if (block_kind() == CodeBlock::Class) {
            check_class_annotation_scope(param.bound);
        }
        lazy_values += 1;
        exec(param.bound, depth);
        lazy_values -= 1;
    }
    return first;
}

// python 3.12: "Cannot use lambda in annotation scope within class scope" (the annotation scopes
// of a class body can see the class variables, their functions could not)
void SemanticAnalyser::check_class_annotation_scope(ExprNode* expr) {
    struct Find: comptime::Walk {
        ExprNode* found = nullptr;
        void      expr(ExprNode*& slot) override {
            if (found != nullptr || slot == nullptr) {
                return;
            }
            switch (slot->kind) {
            case NodeKind::Lambda:
            case NodeKind::ListComp:
            case NodeKind::SetComp:
            case NodeKind::DictComp:
            case NodeKind::GeneratorExp: found = slot; return;
            default: children(slot);
            }
        }
    } find;
    ExprNode* slot = expr;
    find.expr(slot);
    if (find.found == nullptr) {
        return;
    }
    char const* what = find.found->kind == NodeKind::Lambda ? "lambda" : "comprehension";
    SEMA_ERROR(find.found, SemaSyntaxError, fmt::format("Cannot use {} in annotation scope within class scope", what));
}

bool SemanticAnalyser::value_annotation(ExprNode* annotation, bool evaluated, int depth) {
    if (annotation == nullptr || !comptime::is_value_expression(annotation)) {
        return false;
    }
    if (lazy_annotations) {
        // PEP 563: the annotation is its source text, python's compiler still rejects these
        // (but in a lambda or a comprehension)
        struct Find: comptime::Walk {
            ExprNode* found = nullptr;
            void      expr(ExprNode*& slot) override {
                if (found != nullptr || slot == nullptr) {
                    return;
                }
                switch (slot->kind) {
                case NodeKind::NamedExpr:
                case NodeKind::Yield:
                case NodeKind::YieldFrom:
                case NodeKind::Await: found = slot; return;
                case NodeKind::Lambda:
                case NodeKind::ListComp:
                case NodeKind::SetComp:
                case NodeKind::DictComp:
                case NodeKind::GeneratorExp: return;
                default: children(slot);
                }
            }
        } find;
        ExprNode* slot = annotation;
        find.expr(slot);
        if (find.found != nullptr) {
            char const* what = find.found->kind == NodeKind::NamedExpr ? "named expression"
                               : find.found->kind == NodeKind::Await   ? "await expression"
                                                                       : "yield expression";
            SEMA_ERROR(find.found, SemaSyntaxError, fmt::format("{} cannot be used within an annotation", what));
        }
        return true;
    }
    if (evaluated) {
        exec(annotation, depth);
    } else {
        // a function body does not evaluate the annotation, python's compiler still sees a
        // `yield` in it and makes the function a generator
        annotation_makes_generator(annotation);
    }
    return true;
}

// a parameter or return annotation: evaluated where the function is defined (AnnotationView)
TypeExpr* SemanticAnalyser::resolve_annotation(ExprNode* annotation, int depth, bool& valid) {
    // a value, evaluated before (see functiondef)
    if (comptime::is_value_expression(annotation)) {
        valid = false;
        return nullptr;
    }
    if (annotation_view == nullptr) {
        TypeExpr* type = resolve_type(annotation, depth);
        valid          = is_type(type, depth, LOC, false);
        return type;
    }
    Scope scope(bindings);
    int   hidden_begin    = bindings.hidden_begin;
    int   hidden_end      = bindings.hidden_end;
    bindings.hidden_begin = annotation_view->params_start;
    bindings.hidden_end   = int(scope.oldsize);
    // the names of the class body (the type parameters of the method come first)
    Array<StringRef> class_names;
    if (annotation_view->cls != nullptr) {
        for (ClassDef::Attr const& attr: annotation_view->cls->attributes) {
            bool type_param = false;
            if (annotation_view->type_params != nullptr) {
                for (TypeParam const& param: *annotation_view->type_params) {
                    type_param = type_param || param.name == attr.name;
                }
            }
            if (!type_param) {
                bindings.add(attr.name, attr.stmt, attr.type);
                class_names.push_back(attr.name);
            }
        }
    }
    TypeExpr* type        = resolve_type(annotation, depth);
    valid                 = is_type(type, depth, LOC, false);
    bindings.hidden_begin = hidden_begin;
    bindings.hidden_end   = hidden_end;

    // a type naming a name of the class body would be looked up again where it is used (the
    // types are expressions): it is unknown
    struct Uses: comptime::Walk {
        Array<StringRef> const& names;
        bool                    found = false;
        Uses(Array<StringRef> const& names): names(names) {}
        void expr(ExprNode*& slot) override {
            Name* name = cast<Name>(slot);
            if (name != nullptr && contains(names, name->id)) {
                found = true;
            }
            children(slot);
        }
    } uses(class_names);
    ExprNode* slot = annotation;
    if (!class_names.empty()) {
        uses.expr(slot);
    }
    if (uses.found) {
        valid = false;
        return nullptr;
    }
    return type;
}

TypeExpr* SemanticAnalyser::nonlocal(Nonlocal* n, int depth) {
    if (block_kind() == CodeBlock::Module) {
        SEMA_ERROR(n, SemaSyntaxError, "nonlocal declaration not allowed at module level");
        return nullptr;
    }

    FunctionDef* fun = block_kind() == CodeBlock::Function ? cast<FunctionDef>(current_block()->node) : nullptr;
    for (auto& name: n->names) {
        if (fun != nullptr && is_parameter(fun->args, name)) {
            SEMA_ERROR(n, SemaSyntaxError, fmt::format("name '{}' is parameter and nonlocal", str(name)));
            continue;
        }
        if (!scope_declarations.empty()) {
            ScopeDeclarations const& decl = scope_declarations[scope_declarations.size() - 1];
            if (contains(decl.globals, name)) {
                // python reports the first declaration of the name
                SEMA_ERROR(decl.directive(name, n), SemaSyntaxError, fmt::format("name '{}' is nonlocal and global", str(name)));
                continue;
            }
            if (contains(decl.annotated, name)) {
                SEMA_ERROR(n, SemaSyntaxError, fmt::format("annotated name '{}' can't be nonlocal", str(name)));
                continue;
            }
        }
        check_declared_before_use(n, name, "nonlocal");

        // the name must be bound by one of the enclosing functions,
        // the module scope and the current function do not count
        bool found = false;
        if (function_scopes.size() > 0) {
            int start = function_scopes[0];
            int end   = nonlocal_end();
            for (int i = end - 1; i >= start; i--) {
                if (bindings.bindings[i].name == name) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            SEMA_ERROR(n, SemaSyntaxError, fmt::format("no binding for nonlocal '{}' found", str(name)));
        } else if (!scope_declarations.empty()) {
            scope_declarations[scope_declarations.size() - 1].nonlocals.push_back(name);
            scope_declarations[scope_declarations.size() - 1].directives.push_back(n);
        }
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::exprstmt(Expr* n, int depth) { return exec(n->value, depth); }
TypeExpr* SemanticAnalyser::pass(Pass* n, int depth) { return None_t(); }
TypeExpr* SemanticAnalyser::breakstmt(Break* n, int depth) {
    if (loop_depth[loop_depth.size() - 1] <= 0 && except_star_depth[except_star_depth.size() - 1] > 0) {
        SEMA_ERROR(n, SemaSyntaxError, EXCEPT_STAR_JUMP);
    } else if (loop_depth[loop_depth.size() - 1] <= 0) {
        SEMA_ERROR(n, SemaSyntaxError, "'break' outside loop");
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::continuestmt(Continue* n, int depth) {
    if (loop_depth[loop_depth.size() - 1] <= 0 && except_star_depth[except_star_depth.size() - 1] > 0) {
        SEMA_ERROR(n, SemaSyntaxError, EXCEPT_STAR_JUMP);
    } else if (loop_depth[loop_depth.size() - 1] <= 0) {
        SEMA_ERROR(n, SemaSyntaxError, "'continue' not properly in loop");
    }
    return nullptr;
}
// The narrowing of the subject of a match by its patterns
// -------------------------------------------------------
//
// python narrows the type of the subject inside the body of a case: `case int(x):` runs on a
// value that is an int, `case Point(a, b):` on an instance of Point, `case [a, b]:` on a
// sequence. sema analyses the pattern of a case against the type of the subject and narrows the
// subject to the type the pattern can match: the body of the case sees the narrowed type, the
// sub-patterns of a pattern are typed by it.
//
// The narrowing of a union is the intersection of what the pattern can match: `case int(x):` on
// a `i32 | str` narrows the subject to `i32`, `case str() as s:` to `str`. A pattern that can
// match every member narrows nothing (`case _:`), and a pattern that can match none of them is
// not an error: python raises nothing for a case that never runs (only a class pattern raises,
// and matchclass reports it).

// the members of a union (empty when the type is not one)
Array<TypeExpr*> SemanticAnalyser::members_of(TypeExpr* type) const {
    Array<TypeExpr*> members;
    if (is_union(type)) {
        union_members(type, members);
    }
    return members;
}

// the types a value pattern can match: the type of its value, `None` for `case None:`. The name
// of a class of the program (`case Point:`) is a type, not a value: its own type is unknown
static Array<TypeExpr*> value_pattern_types(SemanticAnalyser& sema, MatchValue* pattern, int depth) {
    Array<TypeExpr*> types;
    Name*            name  = cast<Name>(pattern->value);
    if (name != nullptr && sema.find_class(name) != nullptr) {
        return types;
    }
    TypeExpr* value_t = sema.exec(pattern->value, depth);
    if (value_t == nullptr) {
        return types;
    }
    // a singleton (`case None:`, `case True:`) matches the value itself
    if (Constant* cst = cast<Constant>(pattern->value)) {
        if (cst->value.is_type<_None>()) {
            types.push_back(None_t());
        }
        return types;
    }
    // any other value: the pattern matches the values of its type
    types.push_back(value_t);
    return types;
}

// the class a class pattern matches the instances of (nullptr: not a class of the program).
// The builtin types of builtins.pyi (`int`, `str`, ...) are not bound as names of a program:
// `case int(x)` is a class pattern that narrows the subject to an int, see stub_class_of
ClassDef* SemanticAnalyser::class_pattern_class(MatchClass* pattern) {
    return find_class(pattern->cls);
}

// a class of builtins.pyi: a builtin type (int, str, list, ...) or a protocol. The programs do
// not bind them as names, they are the types of the annotations and of the class patterns
bool SemanticAnalyser::builtin_stub_class(ClassDef* cls) const {
    return cls != nullptr && builtin_stub().regular_class(cls) == nullptr;
}

// the builtin type of the stub a class pattern names (`case int(x)`, `case str(x)`): the
// programs do not bind those names, the pattern is a class pattern all the same. The name is
// resolved like an annotation: `float` is bound as an alias of f64 (bindings.cpp), so
// `case float(x)` captures an f64 and not a type named `float`
TypeExpr* SemanticAnalyser::stub_class_of(MatchClass* pattern) {
    Name* name = cast<Name>(pattern->cls);
    if (name == nullptr) {
        return nullptr;
    }
    // the name is bound to a class of the program: it is that class, not a builtin type
    if (BindingEntry const* entry = bindings.find(name->id); entry != nullptr &&
        cast<ClassDef>(entry->value) != nullptr) {
        return nullptr;
    }
    if (StubClass const* cls = builtin_stub().find_class(str(name->id))) {
        TypeExpr* type = make_ref(pattern, cls->name, Type_t());
        // `float` is an alias of f64: the type is named after the native type, like an annotation
        if (BindingEntry const* alias = bindings.find(name->id); alias != nullptr) {
            if (BuiltinType* builtin = cast<BuiltinType>(alias->value); builtin != nullptr &&
                builtin->name != name->id) {
                return make_ref(pattern, str(builtin->name), Type_t());
            }
        }
        return type;
    }
    return nullptr;
}

// the type the class pattern `case int(x)`, `case Point(x)` matches the instances of: the class
// of the program, or the builtin type of the stub (`case int(x)` narrows the subject to an int)
TypeExpr* SemanticAnalyser::class_pattern_type(MatchClass* pattern, int depth) {
    // a class of the program
    if (TypeExpr* cls_t = exec(pattern->cls, depth); cls_t == nullptr || equal(cls_t, Type_t())) {
        if (ClassDef* cls = class_pattern_class(pattern)) {
            return make_ref(pattern, str(cls->name), Type_t());
        }
    }
    return stub_class_of(pattern);
}

// the type a class pattern narrows the subject to: the members of the subject it can match
// (`case int(x)` on an `i32 | str` narrows the subject to `i32`, `case float(q)` on an `f64 | str`
// to `f64`), the class of the pattern otherwise. nullptr: the pattern does not narrow the subject
// (a subject sema could not type, a pattern that matches any value)
TypeExpr* SemanticAnalyser::narrowed_pattern_type(MatchClass* pattern, int depth) {
    if (TypeExpr* cls_t = class_pattern_type(pattern, depth)) {
        TypeExpr* subject = match_subject();
        if (subject != nullptr && !type_is_any(subject) && !members_of(subject).empty() &&
            !narrowing(pattern)) {
            // a class pattern nested in an `as` or in an `|` is analysed against the type the
            // body of the case sees, which its own pattern narrows it to already: the members of
            // that type are its own, narrowing them again would ask the same question again
            narrowing_patterns.push_back(pattern);
            Array<TypeExpr*> members = narrowed_members(pattern, subject, depth + 1);
            narrowing_patterns.pop_back();
            // one member is the type the pattern narrows the subject to (`case int(x)` on an
            // `i32 | str` narrows it to `i32`). Several members are the union of them, but a
            // union made of every member of the subject is the subject itself: the pattern does
            // not narrow it then (`case int(x)` on an `object | str` matches every member) and
            // the class of the pattern is the type it narrows the subject to
            if (members.size() == 1) {
                return members[0];
            }
            if (members.size() > 1 && members.size() < int(members_of(subject).size())) {
                TypeExpr* union_t = make_union(members, pattern);
                if (union_t != nullptr) {
                    return union_t;
                }
            }
        }
        return cls_t;
    }
    return nullptr;
}

// the types a pattern narrows the subject to: the types of the values it matches (`case 1:`,
// `case int:`, `case None:`), the class of a class pattern, the union of the ones of its
// members. An empty list is a pattern that narrows nothing (`case _:`) or that sema cannot type
Array<TypeExpr*> SemanticAnalyser::pattern_types(Pattern* pattern, int depth) {
    Array<TypeExpr*> types;
    if (pattern == nullptr) {
        return types;
    }
    switch (pattern->kind) {
    case NodeKind::MatchAs: {
        // `case x:` binds the subject as it is, `case P(a) as p:` narrows it to P
        MatchAs* as = cast<MatchAs>(pattern);
        return as->pattern.has_value() ? pattern_types(as->pattern.value(), depth) : types;
    }
    case NodeKind::MatchOr: {
        for (Pattern* member: cast<MatchOr>(pattern)->patterns) {
            for (TypeExpr* type: pattern_types(member, depth)) {
                bool seen = false;
                for (TypeExpr* other: types) {
                    seen = seen || equal(other, type);
                }
                if (!seen) {
                    types.push_back(type);
                }
            }
        }
        return types;
    }
    case NodeKind::MatchValue:
        return value_pattern_types(*this, cast<MatchValue>(pattern), depth);
    case NodeKind::MatchSingleton: {
        MatchSingleton* singleton = cast<MatchSingleton>(pattern);
        if (singleton->value.is_type<_None>()) {
            types.push_back(None_t());
        } else {
            // `case True:` / `case False:` match the booleans
            types.push_back(bool_t());
        }
        return types;
    }
    case NodeKind::MatchClass: {
        if (TypeExpr* cls_t = narrowed_pattern_type(cast<MatchClass>(pattern), depth)) {
            types.push_back(cls_t);
        }
        return types;
    }
    default:
        return types;
    }
}

// the members of a subject a pattern can match: the members of a union subject (`case int(x):` on
// an `i32 | str` narrows it to `i32`), the subject itself when it is not a union.
//
// All of them when the pattern does not narrow the subject (`case _:`, `case x:`, `case [a, b]:`)
// or when a member is of unknown type (an `object` can be anything), none when the pattern can
// match none of them: the case never runs then, and python raises nothing for it, so it is not an
// error (only a class pattern raises, and matchclass reports it).
Array<TypeExpr*> SemanticAnalyser::narrowed_members(Pattern* pattern, TypeExpr* subject, int depth) {
    Array<TypeExpr*> members;
    if (pattern == nullptr || subject == nullptr || type_is_any(subject)) {
        return members;
    }
    Array<TypeExpr*> subject_members = members_of(subject);
    if (subject_members.empty()) {
        subject_members.push_back(subject);
    }
    for (TypeExpr* member: subject_members) {
        // a member of unknown type: the pattern may match it, the subject is not narrowed
        if (type_is_any(member)) {
            return subject_members;
        }
        Array<TypeExpr*> types = pattern_types(pattern, depth);
        if (types.empty()) {
            members.push_back(member);
            continue;
        }
        for (TypeExpr* type: types) {
            if (compatible(member, type, depth + 1) || compatible(type, member, depth + 1)) {
                members.push_back(member);
                break;
            }
        }
    }
    return members;
}

// the type the pattern narrows the subject to: the members of the subject it can match, all of
// them (the subject) when it narrows nothing, nullptr when it can match none of them
TypeExpr* SemanticAnalyser::narrow_type(Pattern* pattern, TypeExpr* subject, int depth) {
    if (pattern == nullptr || subject == nullptr || type_is_any(subject)) {
        return nullptr;
    }
    Array<TypeExpr*> members = members_of(subject);
    if (members.empty()) {
        // a single type: the class of a class pattern, the subject otherwise
        Array<TypeExpr*> types = pattern_types(pattern, depth);
        return types.size() == 1 ? types[0] : nullptr;
    }
    Array<TypeExpr*> narrowed = narrowed_members(pattern, subject, depth + 1);
    if (narrowed.size() == members.size()) {
        return nullptr;  // the pattern narrows nothing
    }
    if (narrowed.empty()) {
        // the case never runs: python raises nothing for it, it is not an error
        return nullptr;
    }
    if (narrowed.size() == 1) {
        return narrowed[0];
    }
    return make_union(narrowed, pattern);
}

TypeExpr* SemanticAnalyser::match(Match* n, int depth) {
    TypeExpr* subject_t = exec(n->subject, depth);

    Array<TypeExpr*> types;
    for (auto& b: n->cases) {
        // the pattern narrows the subject for the body of the case: `case int(x):` runs on an
        // int, `case Point(a, b):` on an instance of Point
        TypeExpr* narrowed = narrow_type(b.pattern, subject_t, depth + 1);
        TypeExpr* case_t   = narrowed != nullptr ? narrowed : subject_t;
        match_subjects.push_back(case_t);
        exec_pattern(b.pattern, case_t, depth + 1);
        exec<TypeExpr*>(b.guard, depth + 1);
        types = exec<TypeExpr*>(b.body, depth + 1);
        match_subjects.pop_back();
    }

    return oneof(types);
}
TypeExpr* SemanticAnalyser::inlinestmt(Inline* n, int depth) {
    auto types = exec<TypeExpr*>(n->body, depth);
    return oneof(types);
}

TypeExpr* SemanticAnalyser::matchvalue(MatchValue* n, int depth) {
    exec(n->value, depth);
    return nullptr;
}
TypeExpr* SemanticAnalyser::matchsingleton(MatchSingleton* n, int depth) { return nullptr; }

// [a, *rest, b]: the sub-patterns match the elements of the subject. A sequence pattern matches
// a sequence (a list, a tuple): on another subject - a str, an instance of a class - the
// elements are not known, the sub-patterns are not typed (python raises nothing for it)
TypeExpr* SemanticAnalyser::matchsequence(MatchSequence* n, int depth) {
    TypeExpr*  subject = match_subject();
    TupleType* tuple   = cast<TupleType>(subject);
    bool       seq     = subject != nullptr &&
                     (tuple != nullptr || subject->kind == NodeKind::ArrayType);

    bool has_star = false;
    for (auto* elt: n->patterns) {
        has_star = has_star || elt->kind == NodeKind::MatchStar;
    }

    for (int i = 0; i < int(n->patterns.size()); i++) {
        Pattern*  elt   = n->patterns[i];
        TypeExpr* elt_t = seq ? element_type(subject) : nullptr;

        // (a, b) matched against tuple[i32, str]: each element has its own type
        if (tuple != nullptr && !has_star && n->patterns.size() == tuple->types.size()) {
            elt_t = tuple->types[i];
        }
        exec_pattern(elt, elt_t, depth);
    }
    return nullptr;
}

// {"k": v, **rest}: the sub-patterns match the values of the keys, rest is a dict like the
// subject. A mapping pattern matches a mapping (a dict): the keys are checked against the key
// type of the subject, the values against its value type. On another subject - an instance of a
// class - the keys and the values are not known, the sub-patterns are not typed and `rest` is a
// dict of unknown values (python raises nothing for it)
TypeExpr* SemanticAnalyser::matchmapping(MatchMapping* n, int depth) {
    TypeExpr* subject = match_subject();
    DictType* dict    = cast<DictType>(subject);

    for (auto* key: n->keys) {
        TypeExpr* key_t = exec(key, depth);
        // a key whose type is not the key type of the subject: python does not raise, the case
        // simply does not match (CPython prints 0 for `case {1: v}` on a `dict[str, int]`), so
        // it is not an error. Its value is not known either: the sub-pattern is not typed
        if (dict != nullptr && dict->key != nullptr && key_t != nullptr &&
            !compatible(dict->key, key_t, depth + 1)) {
            for (auto* pat: n->patterns) {
                exec_pattern(pat, nullptr, depth);
            }
            return nullptr;
        }
    }
    for (auto* pat: n->patterns) {
        exec_pattern(pat, dict != nullptr ? dict->value : nullptr, depth);
    }
    if (n->rest.has_value()) {
        DictType* rest_t = nullptr;
        if (dict != nullptr) {
            rest_t        = n->new_object<DictType>();
            rest_t->key   = dict->key;
            rest_t->value = dict->value;
        }
        bindings.add(n->rest.value(), n, rest_t);
    }
    return nullptr;
}

// The names of the attributes matched by the positional sub-patterns of a class pattern,
// returns false when the class does not define a constant __match_args__
static bool match_args(ClassDef* cls, Array<StringRef>& names) {
    int attrid = cls->get_attribute(StringRef("__match_args__"));
    if (attrid == -1) {
        names.clear();
        return true;  // no __match_args__: no positional sub-patterns
    }

    ExprNode* value = nullptr;
    StmtNode* stmt  = cls->attributes[attrid].stmt;
    if (Assign* assign = cast<Assign>(stmt)) {
        value = assign->value;
    } else if (AnnAssign* ann = cast<AnnAssign>(stmt)) {
        value = ann->value.fold(nullptr);
    }

    TupleExpr* tuple = cast<TupleExpr>(value);
    if (tuple == nullptr) {
        return false;
    }
    for (ExprNode* elt: tuple->elts) {
        Constant* cst = cast<Constant>(elt);
        if (cst == nullptr || !cst->value.is_type<String>()) {
            return false;
        }
        names.push_back(StringRef(cst->value.as<String>()));
    }
    return true;
}

// Point(x, y=0): the class must be a class, the sub-patterns match its attributes
TypeExpr* SemanticAnalyser::matchclass(MatchClass* n, int depth) {
    // the class the pattern matches the instances of: a class of the program. A builtin type of
    // the stub (`case int(x)`, `case str(x)`) is not one: it narrows the subject through
    // class_pattern_type. The name of the class is analysed first: a name that is not a class is
    // not looked up in the stub
    TypeExpr* cls_t = exec(n->cls, depth);
    ClassDef* cls   = class_pattern_class(n);

    // a builtin type of the stub (`case int(x)`, `case str(x)`): the programs do not bind it as
    // a name, but the pattern is a class pattern: it narrows the subject to that type, and its
    // single positional sub-pattern captures the value matched (a builtin type has no attributes
    // to match: its sub-patterns are not checked against its attributes)
    bool builtin_cls = cls == nullptr && equal(cls_t, Type_t()) && stub_class_of(n) != nullptr;
    // the type a builtin class pattern narrows the subject to (`case int(x)`: the int of the
    // subject, `case float(q)` on an `f64 | str`: the f64 member)
    TypeExpr* builtin_t = builtin_cls ? narrowed_pattern_type(n, depth) : nullptr;

    if (cls == nullptr && !builtin_cls && cls_t != nullptr) {
        SEMA_ERROR(n, TypeError, "TypeError: called match pattern must be a class");
    }

    // type of the attribute `name` of the class
    auto attr_type = [&](StringRef name) -> TypeExpr* {
        if (cls == nullptr) {
            return nullptr;
        }
        int attrid = cls->get_attribute(name);
        if (attrid == -1) {
            return nullptr;
        }
        ExprNode* type = cls->attributes[attrid].type;
        return type != nullptr && type->kind != NodeKind::Arrow ? type : nullptr;
    };

    // the number of positional sub-patterns a builtin type takes: one, it captures the value
    // matched (`case int(x)`, `case str(x)`, `case list(x)`). A parameterised class (`case
    // list[int]`) is a value pattern: its class is not a name, stub_class_of does not resolve it
    bool takes_one = builtin_t != nullptr;

    if (takes_one && int(n->patterns.size()) > 1) {
        SEMA_ERROR(n,
                   TypeError,
                   fmt::format("TypeError: {}() accepts 1 positional sub-pattern ({} given)",
                               str(n->cls),
                               n->patterns.size()));
    }

    Array<StringRef> names;
    // a class sema cannot see through (a decorator like @dataclass adds __match_args__, a
    // metaclass, unknown bases) or whose __match_args__ is stored later: not checked
    bool known = cls != nullptr && !open_class(cls) && !attribute_may_exist(cls, StringRef("__match_args__")) &&
                 match_args(cls, names);

    if (known && n->patterns.size() > names.size()) {
        SEMA_ERROR(n,
                   TypeError,
                   fmt::format("TypeError: {}() accepts {} positional sub-pattern{} ({} given)",
                               str(cls->name),
                               names.size(),
                               names.size() == 1 ? "" : "s",
                               n->patterns.size()));
    }

    for (int i = 0; i < int(n->patterns.size()); i++) {
        TypeExpr* type = known && i < int(names.size())
                           ? attr_type(names[i])
                           : (builtin_t != nullptr && i == 0 && takes_one ? builtin_t : nullptr);
        exec_pattern(n->patterns[i], type, depth);
    }
    for (int i = 0; i < int(n->kwd_patterns.size()); i++) {
        TypeExpr* type = i < int(n->kwd_attrs.size()) ? attr_type(n->kwd_attrs[i]) : nullptr;
        exec_pattern(n->kwd_patterns[i], type, depth);
    }
    return nullptr;
}

// *rest captures a list of the elements
TypeExpr* SemanticAnalyser::matchstar(MatchStar* n, int depth) {
    if (n->name.has_value()) {
        TypeExpr* elt_t = match_subject();
        ArrayType* rest = nullptr;
        if (elt_t != nullptr) {
            rest        = n->new_object<ArrayType>();
            rest->value = elt_t;
        }
        bindings.add(n->name.value(), n, rest);
    }
    return nullptr;
}

// `case x`, `case Point() as p`: the name has the type of the subject, narrowed to the class of
// a class pattern (`case int() as x` on an `i32 | str` binds `x` as an `i32`)
TypeExpr* SemanticAnalyser::matchas(MatchAs* n, int depth) {
    TypeExpr* type = match_subject();

    if (n->pattern.has_value()) {
        Pattern* pattern = n->pattern.value();
        exec_pattern(pattern, type, depth);

        if (MatchClass* cls = cast<MatchClass>(pattern)) {
            if (TypeExpr* cls_t = narrowed_pattern_type(cls, depth)) {
                type = cls_t;
            }
        }
    }

    if (n->name.has_value()) {
        bindings.add(n->name.value(), n, type);
    }
    return nullptr;
}
TypeExpr* SemanticAnalyser::matchor(MatchOr* n, int depth) {
    for (auto* pat: n->patterns) {
        exec_pattern(pat, match_subject(), depth);
    }
    return nullptr;
}

TypeExpr* SemanticAnalyser::dicttype(DictType* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::arraytype(ArrayType* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::arrow(Arrow* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::builtintype(BuiltinType* n, int depth) { return Type_t(); }
// a type variable is a type: the annotation `x: T` is the variable of the parameter itself
TypeExpr* SemanticAnalyser::typevartype(TypeVarType* n, int depth) { return n; }
TypeExpr* SemanticAnalyser::tupletype(TupleType* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::settype(SetType* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::classtype(ClassType* n, int depth) { return Type_t(); }

TypeExpr* SemanticAnalyser::module(Module* stmt, int depth) {
    // the builtins are before: a module can rebind them with any type
    // (restored at the end: imported modules are analysed on the way)
    int old_module_start = module_start;
    module_start         = int(bindings.bindings.size());

    // the module the analyser analyses owns the objects sema makes (GCObject::new_object), even
    // when it reads another tree: the nodes of an imported module (the declarations of the cache,
    // ImportLib::importfile / add_module). The objects made from them are made under this module,
    // not under the tree they refer to: that module is shared when the cache publishes it, so the
    // objects made from its nodes belong to the analysis that read them, never to its AST.
    //
    // The analyser is the owner, not the module: an analyser that reads several modules (the
    // nested analysis of an import) makes the objects of every one of them under the module it
    // analyses, so a module can be freed without leaving a type of another analysis pointing
    // into its AST. `own` is the module of the analysis, it is what the ownership audit starts
    // from; it is reset when the analysis is over: the objects of the analyser are the objects of
    // the module, and nothing is made under it afterwards
    // the "one name, one type" rule reports a name once per scope: the module is a scope of its
    // own (the names of the functions of the module are reported in theirs)
    PopGuard module_reported(scope_reported, Array<StringRef>());
    PopGuard module_open(scope_open_names, Array<StringRef>());

    // the types made from the builtin types and builtins.pyi belong to this module
    struct OwnerGuard {
        SemanticAnalyser& self;
        GCObject*         previous_owner;
        Module*           previous_own;
        OwnerGuard(SemanticAnalyser& self, Module* module): self(self), previous_owner(GCObject::shared_owner()),
                                        previous_own(self.own) {
            GCObject::shared_owner() = module;
            self.own                 = module;
        }
        ~OwnerGuard() {
            GCObject::shared_owner() = previous_owner;
            self.own                 = previous_own;
        }
    } owner_guard(*this, stmt);

    // the tree the analysis reads right now: the module of an import, the module of the analysis
    // at its own level. The objects sema makes from its nodes are made under the module the
    // analysis analyses (OwnerGuard), never under the tree it reads: that tree is shared when the
    // cache publishes it, so the objects belong to the analysis that read them, not to its AST
    struct ReadGuard {
        SemanticAnalyser& self;
        GCObject*         previous;
        ReadGuard(SemanticAnalyser& self, GCObject* reader): self(self), previous(self.reading) {
            self.reading             = reader;
            GCObject::shared_owner() = self.own;
        }
        ~ReadGuard() {
            GCObject::shared_owner() = previous;
            self.reading             = previous;
        }
    } read_guard(*this, module_start < int(bindings.bindings.size()) ? bindings.bindings[module_start].value : stmt);

    // the module block, its `from __future__` imports (at the top of the module)
    CodeBlock module_block;
    module_block.kind = CodeBlock::Module;
    module_block.node = stmt;
    PopGuard         blocks(code_blocks, module_block);
    Array<StmtNode*> old_future_imports = future_imports;
    future_imports.clear();
    {
        bool first = true;
        for (StmtNode* top: stmt->body) {
            if (Expr* e = cast<Expr>(top)) {
                if (e->value != nullptr && e->value->kind == NodeKind::Comment) {
                    continue;
                }
                Constant* cst = cast<Constant>(e->value);
                if (first && cst != nullptr && cst->value.is_type<String>()) {
                    first = false;
                    continue;  // the docstring
                }
                break;
            }
            first           = false;
            ImportFrom* imp = cast<ImportFrom>(top);
            if (imp == nullptr || !imp->module.has_value() || str(imp->module.value()) != "__future__" ||
                (imp->level.has_value() && imp->level.value() > 0)) {
                break;
            }
            future_imports.push_back(top);
        }
    }
    struct RestoreFuture {
        Array<StmtNode*>& slot;
        Array<StmtNode*>  saved;
        ~RestoreFuture() { slot = saved; }
    } restore_future{future_imports, old_future_imports};

    Array<StringRef> old_module_names = module_names;
    Array<StringRef> old_global_names = global_names;
    module_names.clear();
    global_names.clear();
    collect_bound_names(stmt->body, module_names, true, global_names);

    // the module knows its own name and its package: the relative imports resolve against them
    // (`from .base import x` in pkg.sub reads pkg.base)
    String old_package = module_package;
    module_package     = stmt->package;
    struct RestoreModuleName {
        SemanticAnalyser& self;
        String            package;
        ~RestoreModuleName() { self.module_package = package; }
    } restore_name{*this, old_package};

    // The module variables the `global` statements of the module declare are bound before the
    // module body is analysed, like the forward references: python makes them names of the module
    // even when no statement at module level binds them, so the bodies of the functions (analysed
    // at the end of the module, deferred_functiondefs) see the same binding. The type is not known
    // yet: the first binding of the name (the first function that assigns it) gives it its type
    // (SemanticAnalyser::add_name). A name the module binds with a `def` or a `class` keeps that
    // binding (bindings.find skips the forward entries). The name is *not* added to module_names:
    // that array is what a use of a name before its definition is accepted through, and a `global`
    // declaration does not do that (python raises the NameError of a name never bound)
    Array<StmtNode*> global_declarations;
    collect_global_declarations(stmt->body, global_declarations);
    for (StmtNode* decl: global_declarations) {
        for (Identifier const& name: cast<Global>(decl)->names) {
            if (bindings.find(name) == nullptr) {
                bindings.add(name, decl, nullptr);
            }
        }
    }

    // the module level definitions are bound right away (forward references)
    bind_forward_names(stmt->body);
    struct RestoreForward {
        SemanticAnalyser&  self;
        Array<ForwardName> saved;
        ~RestoreForward() { self.forward_names = saved; }
    } restore_forward{*this, forward_names};

    // the soundness rules of the module are collected before its body is analysed (a store or
    // an `exec` later in the module is already known where it is used); they are restored when
    // the module is left, so an imported module does not open the names of this one
    struct RestoreSoundness {
        SemanticAnalyser& self;
        Array<StringRef>  stored;
        bool              dynamic;
        bool              names;
        Array<StringRef>  namespaces;
        bool              imports;
        Array<StringRef>  lazy;
        Dict<ClassDef*, Array<StringRef>> classes;
        Dict<FunctionDef*, bool>          defaults;
        bool                              any_defaults;
        ~RestoreSoundness() {
            self.lazy_functions           = lazy;
            self.dynamic_imports          = imports;
            self.stored_attributes        = stored;
            self.dynamic_attributes       = dynamic;
            self.dynamic_names            = names;
            self.namespace_dicts          = namespaces;
            self.stored_on_class          = classes;
            self.reassigned_defaults      = defaults;
            self.any_defaults_reassigned  = any_defaults;
        }
    } restore_soundness{*this, stored_attributes, dynamic_attributes, dynamic_names, namespace_dicts,
                         dynamic_imports, lazy_functions, stored_on_class, reassigned_defaults,
                         any_defaults_reassigned};
    dynamic_imports  = false;
    lazy_functions.clear();
    stored_attributes.clear();
    namespace_dicts.clear();
    dynamic_attributes = false;
    dynamic_names      = false;
    stored_on_class.clear();
    reassigned_defaults.clear();
    any_defaults_reassigned = false;
    collect_stored_attributes(stmt);

    // the names reported unresolved by the analysis of a nested module (an import) are not the
    // names of this module: their marks do not suppress anything here
    Array<Name_t*> outer_unresolved = unresolved_marks;
    struct RestoreUnresolved {
        SemanticAnalyser& self;
        Array<Name_t*>    saved;
        ~RestoreUnresolved() {
            self.unresolved_marks = saved;
            self.unresolved_names.clear();
            for (Name_t* name: saved) {
                self.unresolved_names[name] = true;
            }
        }
    } restore_unresolved{*this, outer_unresolved};
    unresolved_marks.clear();
    unresolved_names.clear();

    // create an entry point per module
    FunctionDef* entry = stmt->new_object<FunctionDef>();
    entry->name        = "__init__";

    // inser the module entry up top
    exec(entry, depth);

    bool old_defer = defer_bodies;
    defer_bodies   = true;

    // a module nested too deeply (a sum of thousands of terms) is not analysed further
    StmtNode* current = nullptr;
    try {
        for (auto* stmt: stmt->body) {
            current = stmt;
            if (in(stmt->kind, NodeKind::ClassDef, NodeKind::FunctionDef)) {
                // Sema only for definition, as they do not need to be evaluated
                exec(stmt, depth);
            } else {
                // Sema statement
                exec(stmt, depth);

                // This needs to be executed by the VM
                entry->body.push_back(stmt);
            }
        }
    } catch (RecursionDepthError const& err) {
        SEMA_ERROR(current, RecursionError, err.what());
    }
    stmt->__init__ = entry;

    module_start = old_module_start;

    // the flags of the module about to be analysed: `RestoreAttributes` clears them when the
    // module is done, and the bodies of its functions are deferred (their writes are collected
    // when they are analysed), so a caller that wants to know whether the module wrote a name the
    // analysis cannot see reads this copy, made when the module is done (src/tooling/module.cpp)
    module_flags = {dynamic_names, dynamic_attributes, dynamic_imports};

    // every module level name is bound by its definition now: the forward references are gone
    unbind_forward_names();

    // every module level name is known now
    std::size_t error_count = errors.size();
    try {
        deferred_functiondefs(depth);
    } catch (RecursionDepthError const& err) {
        SEMA_ERROR(nullptr, RecursionError, err.what());
    }
    defer_bodies = old_defer;
    module_names = old_module_names;
    global_names = old_global_names;

    // report the errors of the deferred bodies in source order
    if (errors.size() > error_count) {
        auto line_of = [](SemaException const* err) {
            if (err->stmt != nullptr && err->stmt->lineno > 0) {
                return err->stmt->lineno;
            }
            if (err->expr != nullptr && err->expr->lineno > 0) {
                return err->expr->lineno;
            }
            return -1;
        };

        // errors without a location stay after the error before them
        Array<std::pair<int, std::size_t>> keys;
        int                                last = 0;
        for (std::size_t i = 0; i < errors.size(); i++) {
            int line = line_of(errors[i].get());
            last     = line > 0 ? line : last;
            keys.push_back({last, i});
        }
        std::stable_sort(keys.begin(), keys.end(), [](auto const& a, auto const& b) {
            return a.first < b.first;
        });

        Array<std::unique_ptr<SemaException>> sorted;
        for (auto const& key: keys) {
            sorted.push_back(std::move(errors[key.second]));
        }
        errors = std::move(sorted);
    }

    return nullptr;
};

TypeExpr* SemanticAnalyser::interactive(Interactive* n, int depth) { return nullptr; }
TypeExpr* SemanticAnalyser::functiontype(FunctionType* n, int depth) { return Type_t(); }
TypeExpr* SemanticAnalyser::expression(Expression* n, int depth) { return exec(n->body, depth); }

bool SemanticAnalyser::has_errors() const { return !errors.empty(); }

Array<Diagnostic> SemanticAnalyser::diagnostics(AbstractLexer* lexer) {
    Array<Diagnostic> diagnostics;
    diagnostics.reserve(errors.size());
    for (auto const& error: errors) {
        diagnostics.push_back(error.get()->diagnostic(SemaErrorPrinter::filename(lexer)));
    }
    // the mode again (src/diagnostics.h): `sema_error` already drops what the mode refuses, an
    // error raised outside of it (a direct `errors.push_back`) is filtered here. The codes the
    // command line dropped (`--disable-code`) are *not* dropped here: they are a display choice,
    // the consumers filter them with filter_diagnostics at their own boundary
    return filter_for_mode(diagnostics, options);
}

void SemanticAnalyser::show_diagnostic(std::ostream& out, AbstractLexer* lexer) {
    SemaErrorPrinter printer(out, lexer);

    for (Diagnostic const& diag: diagnostics(lexer)) {
        out << "  ";
        printer.print(diag);
        out << "\n";
    }
}

// ---------------------------------------------------------------------------
// The audit of the ownership of the types sema built for a module
// ---------------------------------------------------------------------------

struct Audit;

// what the object is, for the messages of the audit
static String audit_name(GCObject const* obj) {
    if (Node const* node = dynamic_cast<Node const*>(obj)) {
        return String("node ") + str(node->kind);
    }
    return String(meta::type_name(obj->class_id));
}

// a module: the tree an import binds (the module of the cache, the module of add_module, the
// module a NativeModuleBuilder made). Every module node derives from ModNode (NodeFamily::Module)
static bool is_module_tree(GCObject const* obj) {
    Node const* node = dynamic_cast<Node const*>(obj);
    return node != nullptr && node->family() == NodeFamily::Module;
}

// a tree that lives as long as the process: the declarations of builtins.pyi (builtin_stub, never
// freed) and the static builtin types and constants of src/sema/builtin.cpp (shared roots that are
// not modules). Any other tree can be freed under a reader: the module the cache parsed
// (ImportLib::remove_module frees it), a module a caller published (add_module) or made
// (newmodule) and frees itself. Being shared says the tree is read by several analyses, not that
// it outlives them, so a shared module is not exempted
static bool process_tree(GCObject const* root) {
    return root == builtin_stub().module || (root->shared && !is_module_tree(root));
}

// the object is reported: it is a type of the analysis owned by a tree that can be freed under it
// (`module` is the module the analysis audits): neither the tree of the analysis nor a tree that
// lives as long as the process (process_tree)
static bool audit_foreign(GCObject const* root, GCObject const* module) {
    return root != nullptr && root != module && !process_tree(root);
}

// The walk of the ownership audit (declared in sema.h, used by the tests to check what it
// reaches): the objects sema made for a module are owned by that module (GCObject::new_object
// parents them to GCObject::shared_owner), and a type of this module must not be owned by an AST
// of another one: deleting that module frees the nodes of the type (the cached ClassDef::ctor_t
// of a class of builtins.pyi did).
//
// The walk follows the references of the analysis, not its ownership: the nodes of the tree of
// the module, the types and the values of its bindings and the maps of the analyser. An object is
// reported when its tree is neither the module being audited nor a tree shared by every analysis
// of the process (process_tree: the declarations of builtins.pyi, the static builtin types). A
// module the analysis read - the cache's, a published one, a native one - is foreign even though
// it is shared: the ImportLib or its caller frees it while readers may still hold their types.
// The value of a name an import bound (BindingEntry::imported: the Module of `import m`, the
// ClassDef, FunctionDef or AnnAssign of `from m import x`) is a reference to that module, not a
// type, and is skipped; nothing else is (a ClassType of this analysis whose `def` is a ClassDef of
// another module dangles once that module is freed, it is reported).
Audit::Audit(Module* module, Array<String>& out): module(module), out(out) {}

// an object of the tree of the analysis: the module itself and the objects made under it
// (GCObject::new_object parents them to GCObject::shared_owner)
bool Audit::own(GCObject* obj) const {
    return obj != nullptr && (obj == module || GCObject::owned_by(obj, module));
}

void Audit::object(GCObject* obj) {
    if (obj == nullptr || seen.count(obj) != 0) {
        return;
    }
    seen[obj] = 1;
    reached.insert(obj);

    // the tree of the object: the module being audited is its own, the builtins live as long as
    // the process, any other tree (a module an import bound, shared or not) can be freed under
    // this type
    GCObject* root = GCObject::tree_root(obj);
    if (audit_foreign(root, module)) {
        out.push_back(audit_name(obj) + " is owned by " + audit_name(root) + " at " +
                      fmtstr("{}", (void*)root));
        return;  // the objects it refers to belong to that tree
    }

    if (Node const* node = dynamic_cast<Node const*>(obj)) {
        references(node);
    }
}

// the types and the values of the bindings of the analysis: an object the walk reached is a
// type of this module (the analysis made it, under the module it analyses), one it did not
// reach is reported when its tree is not this module and not a process-lifetime tree. The value
// of a name an import bound (`imported`) is the node of the module read: a reference, skipped.
// The value of any other binding (an assignment, a def of this module) is walked like a type
void Audit::binding(Node* value, TypeExpr* type, bool imported) {
    for (GCObject* obj: {static_cast<GCObject*>(value), static_cast<GCObject*>(type)}) {
        if (obj == nullptr || reached.count(obj) != 0) {
            continue;
        }
        // the value of a name an import bound is the node of the module read (its declaration,
        // the module itself): a reference to that module, not a type of this analysis
        if (obj == value && imported && !own(obj)) {
            continue;
        }
        object(obj);
    }
}

// the nodes of the tree are read, the audit does not change them
void Audit::object(GCObject const* obj) { object(const_cast<GCObject*>(obj)); }

void Audit::objects(Array<GCObject*> const& objects) {
    for (GCObject* obj: objects) {
        object(obj);
    }
}

void Audit::exprs(Array<ExprNode*> const& exprs) {
    for (ExprNode* expr: exprs) {
        object(expr);
    }
}

void Audit::statements(Array<StmtNode*> const& body) {
    for (StmtNode* stmt: body) {
        object(stmt);
    }
}

void Audit::keywords(Array<Keyword> const& keywords) {
    for (Keyword const& keyword: keywords) {
        object(keyword.value);
    }
}

void Audit::arguments(Arguments const& args) {
    auto annotation = [this](Optional<ExprNode*> const& annotation) {
        if (annotation.has_value()) {
            object(annotation.value());
        }
    };
    for (Arg const& a: args.posonlyargs)
        annotation(a.annotation);
    for (Arg const& a: args.args)
        annotation(a.annotation);
    for (Arg const& a: args.kwonlyargs)
        annotation(a.annotation);
    if (args.vararg.has_value())
        annotation(args.vararg.value().annotation);
    if (args.kwarg.has_value())
        annotation(args.kwarg.value().annotation);
    exprs(args.defaults);
    exprs(args.kw_defaults);
    objects(Array<GCObject*>(args.comments.begin(), args.comments.end()));
}

void Audit::type_params(Array<TypeParam> const& params) {
    for (TypeParam const& param: params) {
        object(param.bound);
    }
}

void Audit::decorators(Array<Decorator> const& decorators) {
    for (Decorator const& deco: decorators) {
        object(deco.expr);
        object(deco.comment);
    }
}

void Audit::comprehensions(Array<Comprehension> const& generators) {
    for (Comprehension const& gen: generators) {
        object(gen.target);
        object(gen.iter);
        exprs(gen.ifs);
    }
}

void Audit::patterns(Array<Pattern*> const& patterns) {
    for (Pattern* pattern: patterns) {
        object(pattern);
    }
}

// the operands, the annotations and the types one expression node holds
void Audit::references(Node const* node) {
    switch (node->kind) {
    case NodeKind::Name: {
        object(static_cast<Name const*>(node)->type);
        break;
    }
    case NodeKind::TupleExpr: {
        TupleExpr const* tuple = static_cast<TupleExpr const*>(node);
        exprs(tuple->elts);
        object(tuple->type);
        break;
    }
    case NodeKind::ListExpr:
    case NodeKind::SetExpr: {
        exprs(static_cast<ListExpr const*>(node)->elts);
        break;
    }
    case NodeKind::DictExpr: {
        DictExpr const* dict = static_cast<DictExpr const*>(node);
        exprs(dict->keys);
        exprs(dict->values);
        break;
    }
    case NodeKind::Arrow: {
        Arrow const* arrow = static_cast<Arrow const*>(node);
        exprs(arrow->args);
        object(arrow->returns);
        break;
    }
    case NodeKind::DictType: {
        DictType const* dict = static_cast<DictType const*>(node);
        object(dict->key);
        object(dict->value);
        break;
    }
    case NodeKind::SetType: {
        object(static_cast<SetType const*>(node)->value);
        break;
    }
    case NodeKind::ArrayType: {
        object(static_cast<ArrayType const*>(node)->value);
        break;
    }
    case NodeKind::TupleType: {
        exprs(static_cast<TupleType const*>(node)->types);
        break;
    }
    case NodeKind::ClassType: {
        // ClassType::def is the definition of the class the type names: a type of the analysis
        // made for a class of another module (an import) refers to the class of that module, a
        // node of its AST: the audit walks it and reports it (it dangles once that module is
        // freed)
        ClassType const* class_type = static_cast<ClassType const*>(node);
        if (class_type->def != nullptr) {
            object(class_type->def);
        }
        break;
    }
    case NodeKind::Subscript: {
        // list[int], dict[str, int], Iterable[T]: the annotations of the stubs and the generics
        // of the program are subscripts, their value and their parameter are types of this
        // analysis (a type the audit did not walk is a type it did not check)
        Subscript const* sub = static_cast<Subscript const*>(node);
        object(sub->value);
        object(sub->slice);
        break;
    }
    case NodeKind::Starred:
    case NodeKind::Await:
    case NodeKind::YieldFrom:
    case NodeKind::FormattedValue: {
        object(static_cast<ExprNode const*>(node));
        break;
    }
    case NodeKind::BuiltinType: {
        // a leaf: the builtin types are the static ones of src/sema/builtin.cpp, shared by
        // every analysis (they have no owner and no children)
        break;
    }
    case NodeKind::TypeVarType: {
        // a type variable is a leaf too: its definition is a node of the tree of the module
        // (the audit walks the definitions of the module from their own case)
        break;
    }
    case NodeKind::Placeholder: {
        object(static_cast<Placeholder const*>(node)->expr);
        break;
    }
    case NodeKind::ListComp:
    case NodeKind::GeneratorExp:
    case NodeKind::SetComp: {
        auto const* comp = static_cast<ListComp const*>(node);
        object(comp->elt);
        comprehensions(comp->generators);
        break;
    }
    case NodeKind::DictComp: {
        DictComp const* comp = static_cast<DictComp const*>(node);
        object(comp->key);
        object(comp->value);
        comprehensions(comp->generators);
        break;
    }
    case NodeKind::BinOp:
    case NodeKind::UnaryOp:
    case NodeKind::NamedExpr:
    case NodeKind::IfExp:
    case NodeKind::Yield: {
        auto const* expr = static_cast<ExprNode const*>(node);
        object(expr);
        break;
    }
    case NodeKind::Compare: {
        Compare const* cmp = static_cast<Compare const*>(node);
        object(cmp->left);
        exprs(cmp->comparators);
        objects(Array<GCObject*>(cmp->resolved_operator.begin(),
                                    cmp->resolved_operator.end()));
        break;
    }
    case NodeKind::Call: {
        Call const* call = static_cast<Call const*>(node);
        object(call->func);
        exprs(call->args);
        exprs(call->varargs);
        keywords(call->keywords);
        break;
    }
    case NodeKind::Attribute: {
        object(static_cast<Attribute const*>(node)->value);
        break;
    }
    case NodeKind::JoinedStr: {
        exprs(static_cast<JoinedStr const*>(node)->values);
        break;
    }
    case NodeKind::Slice: {
        Slice const* slice = static_cast<Slice const*>(node);
        if (slice->lower.has_value())
            object(slice->lower.value());
        if (slice->upper.has_value())
            object(slice->upper.value());
        if (slice->step.has_value())
            object(slice->step.value());
        break;
    }
    case NodeKind::XML: {
        XML const* xml = static_cast<XML const*>(node);
        keywords(xml->attributes);
        exprs(xml->children);
        break;
    }
    case NodeKind::FunctionDef: {
        FunctionDef const* def = static_cast<FunctionDef const*>(node);
        arguments(def->args);
        type_params(def->type_params);
        decorators(def->decorator_list);
        if (def->returns.has_value())
            object(def->returns.value());
        object(def->type);
        statements(def->body);
        break;
    }
    case NodeKind::ClassDef: {
        ClassDef const* cls = static_cast<ClassDef const*>(node);
        exprs(cls->bases);
        keywords(cls->keywords);
        objects(Array<GCObject*>(cls->comments.begin(), cls->comments.end()));
        type_params(cls->type_params);
        decorators(cls->decorator_list);
        statements(cls->body);
        for (ClassDef::Attr const& attr: cls->attributes) {
            object(attr.stmt);
            object(attr.type);
        }
        object(cls->ctor_t);
        break;
    }
    case NodeKind::Assign: {
        Assign const* assign = static_cast<Assign const*>(node);
        exprs(assign->targets);
        object(assign->value);
        break;
    }
    case NodeKind::AugAssign: {
        AugAssign const* aug = static_cast<AugAssign const*>(node);
        object(aug->target);
        object(aug->value);
        object(aug->resolved_operator);
        break;
    }
    case NodeKind::AnnAssign: {
        AnnAssign const* ann = static_cast<AnnAssign const*>(node);
        object(ann->target);
        object(ann->annotation);
        if (ann->value.has_value())
            object(ann->value.value());
        break;
    }
    case NodeKind::Return: {
        Return const* ret = static_cast<Return const*>(node);
        if (ret->value.has_value())
            object(ret->value.value());
        break;
    }
    case NodeKind::Delete: {
        exprs(static_cast<Delete const*>(node)->targets);
        break;
    }
    case NodeKind::For: {
        auto const* loop = static_cast<For const*>(node);
        object(loop->target);
        object(loop->iter);
        statements(loop->body);
        statements(loop->orelse);
        break;
    }
    case NodeKind::While: {
        While const* loop = static_cast<While const*>(node);
        object(loop->test);
        statements(loop->body);
        statements(loop->orelse);
        break;
    }
    case NodeKind::If: {
        If const* stmt = static_cast<If const*>(node);
        object(stmt->test);
        statements(stmt->body);
        statements(stmt->orelse);
        exprs(stmt->tests);
        break;
    }
    case NodeKind::With: {
        With const* stmt = static_cast<With const*>(node);
        for (WithItem const& item: stmt->items) {
            object(item.context_expr);
            if (item.optional_vars.has_value())
                object(item.optional_vars.value());
        }
        statements(stmt->body);
        break;
    }
    case NodeKind::Raise: {
        Raise const* stmt = static_cast<Raise const*>(node);
        if (stmt->exc.has_value())
            object(stmt->exc.value());
        if (stmt->cause.has_value())
            object(stmt->cause.value());
        break;
    }
    case NodeKind::Try: {
        Try const* stmt = static_cast<Try const*>(node);
        statements(stmt->body);
        statements(stmt->orelse);
        statements(stmt->finalbody);
        for (ExceptHandler const& handler: stmt->handlers) {
            if (handler.type.has_value())
                object(handler.type.value());
            statements(handler.body);
            object(handler.comment);
        }
        break;
    }
    case NodeKind::Assert: {
        Assert const* stmt = static_cast<Assert const*>(node);
        object(stmt->test);
        if (stmt->msg.has_value())
            object(stmt->msg.value());
        break;
    }
    case NodeKind::Expr: {
        object(static_cast<Expr const*>(node)->value);
        break;
    }
    case NodeKind::TypeAlias: {
        TypeAlias const* alias = static_cast<TypeAlias const*>(node);
        object(alias->value);
        type_params(alias->type_params);
        break;
    }
    case NodeKind::Inline: {
        statements(static_cast<Inline const*>(node)->body);
        break;
    }
    case NodeKind::Match: {
        Match const* stmt = static_cast<Match const*>(node);
        object(stmt->subject);
        for (MatchCase const& case_: stmt->cases) {
            if (case_.guard.has_value())
                object(case_.guard.value());
            object(case_.comment);
            statements(case_.body);
        }
        break;
    }
    case NodeKind::MatchValue: {
        object(static_cast<MatchValue const*>(node)->value);
        break;
    }
    case NodeKind::MatchSequence:
    case NodeKind::MatchOr: {
        patterns(static_cast<MatchSequence const*>(node)->patterns);
        break;
    }
    case NodeKind::MatchMapping: {
        auto const* match = static_cast<MatchMapping const*>(node);
        exprs(match->keys);
        patterns(match->patterns);
        break;
    }
    case NodeKind::MatchClass: {
        MatchClass const* match = static_cast<MatchClass const*>(node);
        object(match->cls);
        patterns(match->patterns);
        patterns(match->kwd_patterns);
        break;
    }
    case NodeKind::MatchAs: {
        auto const* match = static_cast<MatchAs const*>(node);
        if (match->pattern.has_value())
            object(match->pattern.value());
        break;
    }
    case NodeKind::Module: {
        statements(static_cast<Module const*>(node)->body);
        break;
    }
    case NodeKind::Interactive: {
        statements(static_cast<Interactive const*>(node)->body);
        break;
    }
    case NodeKind::Expression: {
        object(static_cast<Expression const*>(node)->body);
        break;
    }
    case NodeKind::FunctionType: {
        FunctionType const* type = static_cast<FunctionType const*>(node);
        exprs(type->argtypes);
        object(type->returns);
        break;
    }
    default:
        break;
    }
}

// Every object sema made for the analysis of `module` is owned by that module (GCObject::new_object
// parents the objects made under a shared_owner to it). The objects owned by a tree that is
// neither this module nor a process-lifetime tree (builtins.pyi, the static builtin types) are
// reported in `out`: they are types of this module that
// point into an AST that can be freed.
void SemanticAnalyser::audit_ownership(Module* module, Array<String>& out) {
    Audit audit(module, out);

    // the tree of the module: the nodes the parser made and the ones sema made under it
    audit.object(module);

    // the types and the values of the bindings (the names an import binds are the nodes of
    // another module: they are read, not built)
    for (BindingEntry const& entry: bindings.bindings) {
        audit.binding(entry.value, entry.type, entry.imported);
    }

    // the maps of the analyser: the receivers of the methods of the builtin types, the default
    // values of the methods, the names sema could not resolve
    for (auto const& entry: container_receivers) {
        audit.object(entry.first);
        audit.object(entry.second);
    }
    for (auto const& entry: class_defaults) {
        audit.object(entry.first);
        audit.object(entry.second);
    }
    for (auto const& entry: unresolved_names) {
        audit.object(entry.first);
    }
}

}  // namespace lython
