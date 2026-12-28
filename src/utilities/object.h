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

        // a shared object (the builtin types, the declarations of builtins.pyi) is used by
        // every analysis, from any thread: what is made from it belongs to the current owner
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

    GCObject* get_gc_parent() const { return parent; }

    // The audit of the ownership of the nodes sema built for a module: `module` is the module
    // sema analysed (SemanticAnalyser::module), the objects of the analysis are made under it
    // (GCObject::shared_owner) or under the objects sema read (GCObject::new_object).
    //
    // Every node sema built that is owned by another tree (the AST of an imported module, the
    // declarations of builtins.pyi) is reported: deleting that module frees the nodes the types
    // of this module point into (the cached ClassDef::ctor_t of a class of builtins.pyi did).
    // `out` gets one message per node sema built, `seen` stops the walk at the objects already
    // visited (a node is reachable from several others). The nodes of the tree of `module` are
    // its own: they are walked, never reported.
    void audit_sema_types(GCObject const* module, Array<String>& out,
                          std::unordered_map<GCObject*, int>& seen) const;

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