#ifndef LYTHON_OBJECT_HEADER
#define LYTHON_OBJECT_HEADER

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "dependencies/coz_wrap.h"
#include "dtypes.h"

namespace lython {

// The ids of the AST nodes of the module being parsed: they are handed out in the order the
// nodes are created, a node keeps its id for as long as it lives (moving it to another parent,
// copying its location, merging a display into another one do not change it) and the ids of one
// module are 1, 2, ... in creation order.
//
// The parser opens the sequence for the module it parses (Parser::parse_module) and closes it
// when it is done with it. A node built outside of a parse gets no id (0), and so does a node
// built after the parse: a copy of the tree (a TreeWalk pass, `new_from` -> `new_object`) is a
// new node and is not numbered, nor are the nodes sema and lowering make.
//
// The sequence is per thread: two threads parsing at the same time (the VM of several modules,
// an import during the analysis of another module) each number their own module from 1, so the
// ids of one source never depend on what another thread does. A thread_local counter is enough
// for that (one thread at a time touches one counter, no lock, no TLS lookup beyond the one the
// counter itself needs) and it is what keeps the ids of a module reproducible: the same source
// parsed twice gives the same ids, whatever the other threads of the process did.
class NodeIds {
    public:
    // the next id of the module being parsed, 0 when there is none
    static uint32 next() {
        if (depth() == 0) {
            return 0;
        }
        return counter()++;
    }

    // start numbering the nodes of a new module of this thread. From 1 when no module is being
    // parsed yet; a nested begin() (a module parsed while another one is being parsed) continues
    // the counter of the outer one, so the ids of the two modules stay distinct.
    static void begin() { depth() += 1; }

    // the module being parsed is done with: its nodes keep their ids, the ones built from now on
    // (by the passes) get no id. The next module of this thread is numbered from 1 again.
    static void end() {
        if (depth() > 0) {
            depth() -= 1;
            if (depth() == 0) {
                counter() = 1;
            }
        }
    }

    private:
    static int& depth() {
        static thread_local int value = 0;
        return value;
    }

    static uint32& counter() {
        static thread_local uint32 value = 1;
        return value;
    }
};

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