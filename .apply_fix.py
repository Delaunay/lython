#!/usr/bin/env python3
"""Apply the ownership fix, keeping the line endings of each file (they are CRLF in this tree)."""
import subprocess
import sys


def load(path):
    data = subprocess.run(["git", "show", "HEAD:" + path], capture_output=True).stdout
    return data.decode("utf-8").replace("\r\n", "\n"), b"\r\n" in data


def save(path, text, crlf):
    text = text.replace("\r\n", "\n")
    if crlf:
        text = text.replace("\n", "\r\n")
    open(path, "wb").write(text.encode("utf-8"))


def edit(path, pairs):
    text, crlf = load(path)
    for old, new in pairs:
        if old not in text:
            sys.exit("not found in {}: {}".format(path, old[:90]))
        text = text.replace(old, new, 1)
    save(path, text, crlf)


# ------------------------------------------------------------------ object.h
edit("src/utilities/object.h", [
    ("    Array<GCObject*> const& get_children() const { return children; }\n",
     "    GCObject* get_gc_parent() const { return parent; }\n"
     "\n"
     "    // The objects of the tree that are not owned by `module` (the module sema analysed): the\n"
     "    // types sema built from a node of another module (builtins.pyi, an imported module) point\n"
     "    // into an AST that can be freed. `out` gets one message per object, `seen` stops the walk\n"
     "    // at the objects already visited (a type can be owned by several objects)\n"
     "    void audit_ownership(GCObject const* module, Array<String>& out,\n"
     "                         std::unordered_map<GCObject*, int>& seen) const;\n"
     "\n"
     "    Array<GCObject*> const& get_children() const { return children; }\n"),
])

# ----------------------------------------------------------------- object.cpp
text, crlf = load("src/utilities/object.cpp")
addition = '''
// What the object is, for the audit of the ownership of a tree
static String object_name(GCObject const* obj) {
    if (Node const* node = dynamic_cast<Node const*>(obj)) {
        return String("node ") + str(node->kind);
    }
    return String(meta::type_name(obj->class_id));
}

// The objects of the tree that are not owned by `module` (the module sema analysed): the types
// sema built from a node of another module (builtins.pyi, an imported module) point into an AST
// that can be freed (the cached ClassDef::ctor_t of a class of builtins.pyi did). An object
// whose parent is another module is not reported: the objects made under the owner of an
// analysis (GCObject::shared_owner) belong to the module being analysed
void GCObject::audit_ownership(GCObject const* module, Array<String>& out, std::unordered_map<GCObject*, int>& seen) const {
    if (seen.find(const_cast<GCObject*>(this)) != seen.end()) {
        return;
    }
    seen[const_cast<GCObject*>(this)] = 1;

    if (parent != nullptr && parent != module && parent->parent != module) {
        out.push_back(object_name(this) + " is owned by " + object_name(parent));
    }

    for (GCObject* child: children) {
        if (child != nullptr) {
            child->audit_ownership(module, out, seen);
        }
    }
}

'''
tail = "}  // namespace lython\n"
assert text.endswith(tail), repr(text[-40:])
text = text[: -len(tail)] + addition + tail
save("src/utilities/object.cpp", text, crlf)

# ------------------------------------------------------------------ sema.h
edit("src/sema/sema.h", [
    ('#include "sema/importlib.h"\n#include "utilities/printing.h"\n',
     '#include "sema/importlib.h"\n#include "utilities/object.h"\n#include "utilities/printing.h"\n'),
    ("    Arrow* build_constructor_type(ExprNode* fun, ClassDef* cls, int depth);\n",
     "    Arrow* build_constructor_type(ExprNode* fun, ClassDef* cls, int depth);\n"
     "\n"
     "    // The types sema returns are owned by the module it analyses (GCObject::shared_owner, set\n"
     "    // by module()): a type built from a node it does not own (a class of builtins.pyi, the\n"
     "    // builtin types) would be freed with the declarations of the stub, or cached on a class of\n"
     "    // another module. `owned` makes a type belong to the module being analysed, `owned_types`\n"
     "    // holds the ones it made (they are freed with the module)\n"
     "    Array<TypeExpr*> owned_types;\n"
     "\n"
     "    // the type sema returns: `type` when it is already owned by the module being analysed, a\n"
     "    // copy of it under the module otherwise\n"
     "    TypeExpr* owned(TypeExpr* type);\n"
     "\n"
     "    // the reference sema makes to a type (a name of a type, the parameter of a generic): it is\n"
     "    // a type of the module being analysed, not a node of the annotation it was made from\n"
     "    ExprNode* owned_ref(ExprNode* ref);\n"
     "\n"
     "    // the references sema made (they are freed with the module)\n"
     "    Array<ExprNode*> owned_refs;\n"),
])

# ------------------------------------------------------------------ sema.cpp
edit("src/sema/sema.cpp", [
    ("ClassDef* SemanticAnalyser::get_class(ExprNode* classref, int depth) { return find_class(classref); }\n",
     "ClassDef* SemanticAnalyser::get_class(ExprNode* classref, int depth) { return find_class(classref); }\n"
     "\n"
     "// The type sema returns belongs to the module it analyses: a type made from a node it does not\n"
     "// own (a class of builtins.pyi, the builtin types) is copied under the module\n"
     "// (GCObject::copy keeps the type, its parent is the module). A type is copied once: the\n"
     "// analysis of a call asks for the same type several times\n"
     "TypeExpr* SemanticAnalyser::owned(TypeExpr* type) {\n"
     "    if (type == nullptr || type->shared) {\n"
     "        return type;  // the builtin types are shared by the whole process\n"
     "    }\n"
     "    GCObject* owner = GCObject::shared_owner();\n"
     "    if (owner == nullptr || type->get_gc_parent() == owner) {\n"
     "        return type;\n"
     "    }\n"
     "    for (TypeExpr* made: owned_types) {\n"
     "        if (made == type) {\n"
     "            return made;\n"
     "        }\n"
     "    }\n"
     "    TypeExpr* copy = owner->template copy<TypeExpr>(type);\n"
     "    owned_types.push_back(copy);\n"
     "    return copy;\n"
     "}\n"
     "\n"
     "// The reference sema makes to a type (a name of a type, the parameter of a generic): it is a\n"
     "// type of the module being analysed, not a node of the annotation it was made from (an\n"
     "// annotation of builtins.pyi, of an imported module)\n"
     "ExprNode* SemanticAnalyser::owned_ref(ExprNode* ref) {\n"
     "    if (ref == nullptr || ref->shared) {\n"
     "        return ref;\n"
     "    }\n"
     "    GCObject* owner = GCObject::shared_owner();\n"
     "    if (owner == nullptr || ref->get_gc_parent() == owner) {\n"
     "        return ref;\n"
     "    }\n"
     "    for (ExprNode* made: owned_refs) {\n"
     "        if (made == ref) {\n"
     "            return made;\n"
     "        }\n"
     "    }\n"
     "    ExprNode* copy = owner->template copy<ExprNode>(ref);\n"
     "    owned_refs.push_back(copy);\n"
     "    return copy;\n"
     "}\n"),
    # the reference sema makes is a type of the module
    ("Name* SemanticAnalyser::make_ref(Node* parent, StringRef const& name, ExprNode* type) {\n"
     "    return bindings.make_reference(parent, name, type);\n"
     "}\n",
     "Name* SemanticAnalyser::make_ref(Node* parent, StringRef const& name, ExprNode* type) {\n"
     "    return cast<Name>(owned_ref(bindings.make_reference(parent, name, type)));\n"
     "}\n"),
    # the type of an annotation sema resolved is a type of the module
    ("    TypeExpr* value_t_t = exec(type, depth);\n",
     "    TypeExpr* value_t_t = owned(exec(type, depth));\n"),
    # the type of a name is a type of the module
    ("    if (entry) {\n"
     "        if (!n->shared) {\n"
     "            n->type = entry->type;\n"
     "        }\n"
     "        return entry->type;\n"
     "    }\n",
     "    if (entry) {\n"
     "        if (!n->shared) {\n"
     "            n->type = entry->type;\n"
     "        }\n"
     "        return owned(entry->type);\n"
     "    }\n"),
])

# -------------------------------------------------------------- sema_call.cpp
edit("src/sema/sema_call.cpp", [
    ("        if (def->async && !def->generator) {\n"
     "            return make_object_type(\"coroutine\", arrow->returns, n);\n"
     "        }\n"
     "        return arrow->returns;\n",
     "        if (def->async && !def->generator) {\n"
     "            return make_object_type(\"coroutine\", arrow->returns, n);\n"
     "        }\n"
     "        // the return type is the arrow of the declaration (of another module for an imported\n"
     "        // function): the module being analysed owns it\n"
     "        return owned(arrow->returns);\n"),
    ("            return fun != nullptr && fun->type != nullptr ? fun->type->returns : nullptr;\n",
     "            return fun != nullptr && fun->type != nullptr ? owned(fun->type->returns) : nullptr;\n"),
    ("        return arrow->returns;\n    }\n\n    // values that cannot be called:",
     "        return owned(arrow->returns);\n    }\n\n    // values that cannot be called:"),
])

# ----------------------------------------------------------------- nodes.h
edit("src/ast/nodes.h", [
    ("    Arrow* ctor_t = nullptr;\n",
     "    // the type of the constructor sema built: it belongs to the module sema analysed, not to\n"
     "    // this class (a class of builtins.pyi is shared by every analysis). Sema sets it only for\n"
     "    // a class of the program it analysed (see SemanticAnalyser::build_constructor_type)\n"
     "    Arrow* ctor_t = nullptr;\n"),
])

# ----------------------------------------------------------------- names.h
edit("src/utilities/names.h", [
    ("    // a copy is the id (and the view of the debugger)\n"
     "    StringRef(StringRef const& name) = default;\n",
     "    // a copy is the id (and the view of the debugger)\n"
     "    StringRef(StringRef const& name) = default;\n"
     "\n"
     "    // a reference to a name that was never in the database (a copy of a freed object): the\n"
     "    // printing of a debug dump must not read the database with it\n"
     "    StringRef(std::nullptr_t): ref(0) {}\n"),
])

print("applied")