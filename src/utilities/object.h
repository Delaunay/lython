#ifndef LYTHON_OBJECT_HEADER
#define LYTHON_OBJECT_HEADER

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "dependencies/coz_wrap.h"
#include "dtypes.h"

namespace lython {

// The ids of the AST nodes of the module being analysed: they are handed out in the order the
// nodes are created, a node keeps its id for as long as it lives (moving it to another parent,
// copying it, a pass rewriting it do not change it) and the ids of one module are 1, 2, ... in
// creation order: the same source always gives the same ids.
//
// The parser opens the sequence for the module it parses (Parser::parse_module) and closes it
// when it is done with it. A node built by a pass (sema, lowering, ...) takes the next id of the
// module being analysed; outside of a parse a node gets no id (0).
// The sequence is only opened again when no module is being parsed: the module parsed by an
// import during the analysis of another one keeps the ids of its own importer, so that the ids
// of a module never collide with the ones of its own.
class NodeIds {
    public:
    // the next id of the module being analysed, 0 when there is none
    static uint32 next() {
        if (depth_() == 0) {
            return 0;
        }
        return counter().fetch_add(1, std::memory_order_relaxed);
    }

    // start numbering the nodes of a new module, from 1 (a module parsed while another one is
    // being analysed keeps the ids of the running module)
    static void begin() { depth_().fetch_add(1, std::memory_order_relaxed); }

    // the module being parsed is done with: its nodes keep their ids, the ones built from now on
    // (by the passes) are numbered after them
    static void end() {
        int left = depth_().fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (left < 0) {
            depth_().store(0, std::memory_order_relaxed);
            return;
        }
        if (left == 0) {
            // the next module starts at 1
            counter().store(1, std::memory_order_relaxed);
        }
    }

    // the number of the ids handed out so far: the last one is `count() - 1`
    static uint32 count() { return counter().load(std::memory_order_relaxed) - 1; }

    private:
    static std::atomic<int>& depth_() {
        static std::atomic<int> value{0};
        return value;
    }

    static std::atomic<uint32>& counter() {
        static std::atomic<uint32> value{1};
        return value;
    }
};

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

    // the stable id of an AST node (see NodeIds), 0 for every other GC object and for a node
    // built outside of a parse
    uint32 id = 0;

    // shared by the analyses of the process (and their threads): it never gets new children
    // while an owner is set, see new_object
    bool shared = false;

    // the owner of the objects made from shared objects, per thread (sema: the module it
    // analyses)
    static GCObject*& shared_owner();
    static std::mutex& shared_mutex();

    // mark this object and everything it owns as shared
    void share_recursively();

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

    GCObject* get_gc_parent() const { return parent; }

    private:
    GCObject* parent = nullptr;

    static void private_free(GCObject* child);
};

}  // namespace lython
#endif