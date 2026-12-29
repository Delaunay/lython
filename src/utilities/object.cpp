#include "object.h"
#include "logging/logging.h"
#include "ast/nodes.h"
#include "utilities/recursion.h"

namespace lython {

void GCObject::remove_child(GCObject* child, bool dofree) {

    GCObject* result = nullptr;
    int       i      = int(children.size()) - 1;

    for (; i >= 0; i--) {
        if (children[i] == child) {
            break;
        }
    }

    // FIXME: this should never happen
    if (i == -1) {
        kwerror(outlog(), "Trying to remove (child: {}) from (parent: {}), (child->parent: {});"
                "but the child was not found",
                (void*)child,
                (void*)this,
                (void*)child->parent);
        return;
    } else {
        kwinfo(outlog(), "Removed (child: {}) from (parent: {})", (void*)child, (void*)this);
    }
    // lyassert(i != -1, "Should find child");

    Array<GCObject*>::iterator data = children.begin() + i;
    children.erase(data);
    child->parent = nullptr;

    if (dofree) {
        free(child);
    }
}

void GCObject::remove_child_if_parent(GCObject* child, bool dofree) {
    if (child && child->parent == this) {
        remove_child(child, dofree);
    }
}

// the indentation of a dump stops growing at this depth: a tree nested thousands of times (a
// sum of thousands of terms) is dumped in linear time and size
static int const max_dump_indent = 64;

void GCObject::dump(std::ostream& out) {
    std::unordered_map<GCObject*, int> visited;

    dump_recursive(out, visited, -1, 0);
}

void GCObject::dump_recursive(std::ostream& out, std::unordered_map<GCObject*, int>& visited, int prev, int depth) {
    String indent(std::size_t(std::min(depth, max_dump_indent) * 2), ' ');

    // a tree nested too deeply is cut
    if (stack_exhausted()) {
        out << indent << "..." << std::endl;
        return;
    }

    // Cycles should be impossible here
    int    index   = prev < 0 ? int(visited.size()) : prev;
    String warning = prev >= 0 ? "DUPLICATE" : "";

    if (class_id == meta::type_id<Constant>()) {
        Constant* value = reinterpret_cast<Constant*>(this);

        std::stringstream ss;
        ss << value->value;

        out << indent << index << ". " << meta::type_name(class_id) << warning << " " << ss.str() << std::endl;
    } else {
        out << indent << index << ". " << meta::type_name(class_id) << warning << std::endl;
    }

    for (auto obj: children) {
        auto it    = visited.find(obj);
        int  found = it != visited.end() ? it->second : -1;

        if (found < 0) {
            int next     = int(visited.size());
            visited[obj] = next;
        }

        obj->dump_recursive(out, visited, found, depth + 1);
    }
}

void GCObject::private_free(GCObject* child) {
    int cclass_id = child->class_id;

    child->~GCObject();

    manual_free(cclass_id, 1);
    device::CPU().free((void*)child, 1);
}

void GCObject::free(GCObject* child) {
    // Remove from parent right away
    if (child->parent != nullptr) {
        child->parent->remove_child(child, false);
        lyassert(child->parent == nullptr, "parent should be null");
    }

    private_free(child);
}

GCObject::~GCObject() {
    COZ_BEGIN("T::GCObject::delete");

    // free children, without recursion: a deeply nested tree (a sum of thousands of terms
    // is as many nested BinOp) would overflow the stack. The children of a child are taken
    // before it is freed, its own destructor has nothing left to free
    Array<GCObject*> pending;
    pending.swap(children);

    while (!pending.empty()) {
        GCObject* obj = pending.back();
        pending.pop_back();
        obj->parent = nullptr;

        for (GCObject* child: obj->children) {
            pending.push_back(child);
        }
        obj->children.clear();

        private_free(obj);
    }

    COZ_PROGRESS_NAMED("GCObject::delete");
    COZ_END("T::GCObject::delete");

    lyassert(children.size() == 0,
           "Makes sure nobody added more nodes while we were busy destroying them");
}

GCObject*& GCObject::shared_owner() {
    static thread_local GCObject* owner = nullptr;
    return owner;
}

std::mutex& GCObject::shared_mutex() {
    static std::mutex mu;
    return mu;
}

void GCObject::share_recursively() {
    shared = true;
    for (GCObject* child: children) {
        if (child != nullptr && !child->shared) {
            child->share_recursively();
        }
    }
}


// What the object is, for the audit of the ownership of a tree
static String object_name(GCObject const* obj) {
    if (Node const* node = dynamic_cast<Node const*>(obj)) {
        return String("node ") + str(node->kind);
    }
    return String(meta::type_name(obj->class_id));
}

// the objects of the analysis are made under the module (GCObject::shared_owner) or under the
// objects sema read (GCObject::new_object): `obj` is one of them when it is the module or one of
// the nodes of its tree
static bool is_module_node(GCObject const* obj, GCObject const* module) {
    // the parent chain: an object is made under the object sema read (GCObject::new_object) or
    // under the module (GCObject::shared_owner), the chain of its parents is the tree it belongs to
    for (GCObject const* node = obj; node != nullptr; node = node->get_gc_parent()) {
        if (node == module) {
            return true;
        }
    }
    return false;
}

// The objects sema built for a module are made under the module (GCObject::shared_owner) or
// under the objects sema read (GCObject::new_object). One of them owned by another tree is a
// type of this module that points into an AST it does not own: deleting that module frees the
// nodes of the type (the cached ClassDef::ctor_t of a class of builtins.pyi did).
//
// The walk starts at the module (the objects sema made under it are its children, the ones made
// under a node of another module are reached through the bindings and the attributes of the
// module) and stops at the objects that belong to another module: the declarations of
// builtins.pyi and the AST of an imported module are owned by their own module, the types sema
// read from them are not built for this one. The builtin types and the constants are shared by
// the whole process (they are never freed).
void GCObject::audit_sema_types(GCObject const* module, Array<String>& out,
                                std::unordered_map<GCObject*, int>& seen) const {
    if (seen.find(const_cast<GCObject*>(this)) != seen.end()) {
        return;
    }
    seen[const_cast<GCObject*>(this)] = 1;

    if (this != module && shared) {
        return;  // the builtin types, the declarations of builtins.pyi, the constants
    }
    if (Node const* node = dynamic_cast<Node const*>(this)) {
        if (node->kind == NodeKind::BuiltinType) {
            return;
        }
    }

    // the parent is the module or one of its nodes: the object was made under it. Any other
    // parent is a tree of another module (the AST of an imported module, the declarations of
    // builtins.pyi); the children of such a node are its own, they are not walked
    if (parent != nullptr && parent != module && !is_module_node(parent, module)) {
        out.push_back(object_name(this) + " is owned by " + object_name(parent));
        return;  // the children of a node of another module are its own
    }

    for (GCObject* child: children) {
        if (child != nullptr) {
            child->audit_sema_types(module, out, seen);
        }
    }
}

}  // namespace lython
