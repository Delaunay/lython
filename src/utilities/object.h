#ifndef LYTHON_OBJECT_HEADER
#define LYTHON_OBJECT_HEADER

#include <memory>
#include <mutex>
#include <unordered_map>

#include "dependencies/coz_wrap.h"
#include "dtypes.h"

namespace lython {

struct GCObject {
    public:
    template <typename T, typename... Args>
    T* new_object(Args&&... args) {
        COZ_BEGIN("T::GCObject::new_object");

        T* obj = GCObject::new_root<T>(args...);

        // a shared object (the builtin types, the declarations of builtins.pyi) is used by every
        // analysis, from any thread: what is made from it belongs to the current owner
        if (shared) {
            if (GCObject* owner = shared_owner()) {
                owner->add_child(obj);
            } else {
                std::lock_guard<std::mutex> lock(shared_mutex());
                add_child(obj);
            }
        } else {
            add_child(obj);
        }

        COZ_PROGRESS_NAMED("GCObject::new_object");
        COZ_END("T::GCObject::new_object");
        return obj;
    }

    template <typename T, typename... Args>
    static T* new_root(Args&&... args) {

        auto& alloc = get_allocator<T>();

        // allocate
        T* memory = alloc.allocate(1);

        // construct
        T* obj        = new ((void*)memory) T(std::forward<Args>(args)...);
        obj->class_id = meta::type_id<T>();

        return obj;
    }

    template <typename T>
    typename std::remove_const<T>::type* copy(T* obj) {
        COZ_BEGIN("T::GCObject::copy");
        using NoConstT = typename std::remove_const<T>::type;

        auto& alloc = get_allocator<NoConstT>();

        // allocate
        NoConstT* memory = alloc.allocate(1);
        // construct
        NoConstT* nobj = new ((void*)memory) NoConstT(*obj);

        nobj->class_id = meta::type_id<NoConstT>();
        nobj->parent   = this;

        COZ_PROGRESS_NAMED("GCObject::copy");
        COZ_END("T::GCObject::copy");
        return nobj;
    }

    //! Make an object match the lifetime of the parent
    template <typename T>
    void add_child(T* child) {
        children.push_back(child);
        child->parent = this;
    }

    template <typename T, typename D>
    void add_child(Unique<T, D> child) {
        GCObject* obj = child.release();
        add_child(obj);
    }

    void remove_child(GCObject* child, bool dofree);

    void remove_child_if_parent(GCObject* child, bool dofree);

    void move(GCObject* newparent) {
        if (parent != nullptr) {
            parent->remove_child(this, false);
        }
        newparent->add_child(this);
    }

    static void free(GCObject* child);

    void dump(std::ostream& out);

    virtual ~GCObject();

    int class_id;

    // shared by the analyses of the process (and their threads): it never gets new children
    // while an owner is set, see new_object
    bool shared = false;

    // the owner of the objects made from shared objects, per thread (sema: the module it
    // analyses)
    static GCObject*& shared_owner();
    static std::mutex& shared_mutex();

    // mark this object and everything it owns as shared
    void share_recursively();

    // true when `obj` is shared and its tree is not freed under it: every analysis of the
    // process reads it, from any thread. The types sema makes from a node of such a tree belong
    // to the module it analyses (GCObject::new_object), so a module can be freed without leaving
    // a type of another module pointing into its AST (see SemanticAnalyser::audit_ownership)
    bool shared_tree() const { return shared && GCObject::tree_root(const_cast<GCObject*>(this)) == this; }

    GCObject* get_gc_parent() const { return parent; }

    // the root of the tree `obj` belongs to: the object it is owned by, all the way up
    static GCObject* tree_root(GCObject* obj) {
        GCObject* root = obj;
        while (root != nullptr && root->parent != nullptr) {
            root = root->parent;
        }
        return root;
    }

    // true when `obj` is `tree` or one of the objects it owns
    static bool owned_by(GCObject const* obj, GCObject const* tree) {
        for (GCObject const* node = obj; node != nullptr; node = node->parent) {
            if (node == tree) {
                return true;
            }
        }
        return false;
    }

    Array<GCObject*> const& get_children() const { return children; }

    private:
    void dump_recursive(std::ostream& out, std::unordered_map<GCObject*, int>& visited, int prev, int depth);

    template <typename T>
    static AllocatorCPU<T>& get_allocator() {
        static auto alloc = AllocatorCPU<T>();
        return alloc;
    }

    protected:
    Array<GCObject*> children;

    private:
    GCObject* parent = nullptr;

    static void private_free(GCObject* child);
};

}  // namespace lython
#endif