#ifndef LYTHON_METADATA_H
#define LYTHON_METADATA_H

#include <atomic>
#include <mutex>
#include <cstdint>
#include <string>
#include <deque>
#include <tuple>
#include <vector>
#include <functional>
#include <unordered_map>
#include <ostream>

namespace lython {

struct Value;

using ValueDeleter = void(*)(void*, Value&);
using ValueCopier  = Value(*)(Value const&);
using ValueAssign  = void(*)(Value&, Value const&);
using ValuePrinter = void(*)(std::ostream&, Value const&);
using ValueHash    = std::size_t(*)(Value const&);
using ValueRef      = Value(*)(Value&);

struct _None {
    bool operator== (_None const& val) const {
        return true;
    }
};

struct _Invalid {
   bool operator== (_Invalid const& val) const {
        return true;
    }  
};
struct Color;
struct Pointi;
struct Pointf;

namespace meta {

#define KIWI_VALUE_TYPES(X)     \
    X(bool, i1)      \
    X(uint64, u64)   \
    X(int64, i64)    \
    X(uint32, u32)   \
    X(int32, i32)    \
    X(uint16, u16)   \
    X(int16, i16)    \
    X(uint8, u8)     \
    X(int8, i8)      \
    X(float32, f32)  \
    X(float64, f64)  \
    X(Color, color)  \
    X(Pointi, pi)    \
    X(Pointf, pf)    \
    X(Function, fun) \
    X(_None, none)   \
    X(_Invalid, invalid)

enum class ValueTypes
{
#define ENUM(type, name) name,
    KIWI_VALUE_TYPES(ENUM)
#undef ENUM
    Max
};


bool& is_type_registry_available();

// NOTE: All those should not depend on each other during deinit time
// https://isocpp.org/wiki/faq/ctors#construct-on-first-use-v2
// The counters are updated by every thread allocating (relaxed atomics: statistics only)
struct AllocationStat {
    std::atomic<int> allocated{0};
    std::atomic<int> deallocated{0};
    std::atomic<int> bytes{0};
    std::atomic<int> size_alloc{0};
    std::atomic<int> size_free{0};
    std::atomic<int> startup_count{0};

    static void add(std::atomic<int>& counter, int n) { counter.fetch_add(n, std::memory_order_relaxed); }
};


// Data and Function cannot use the same void
using VoidFunction = void(*)();
using VoidObject = void*;


struct Property {
    Property(std::string const& n, int t, int s, VoidFunction na = nullptr, VoidFunction m=nullptr) :
        name(n), type(t), size(s), native(na), method(m)
    {}

    std::string name;
    int  type = -1; 
    int  offset = -1;
    int  size = -1;
    bool callable = false;

    template<typename ClassT>
    void setattr(ClassT& obj, Value value);

    template<typename ClassT>
    Value getattr(ClassT& obj);

    Value getattr(void* obj);

    // Note: we could override the getattr/setattr here as well
    VoidFunction native = nullptr;
    VoidFunction method = nullptr;

    struct Value (*impl_getattr)(void*) = nullptr;
    void (*impl_setattr)(void*, struct Value) = nullptr;
    // returns a pointer to the attribute (only for data members)
    struct Value (*impl_getattrref)(void*) = nullptr;

    template<typename ClassT, typename ...Args>
    Value call(ClassT& obj, void* mem, Args... args);
};

// Properties
template<typename MemberT, typename ClassT, MemberT ClassT::*member>
struct AttrAccessor {
    static Value getattr(void* obj);

    static Value getattrref(void* obj);

    static void setattr(void* obj, struct Value value);
};


struct ClassMetadata {
    std::string         name;
    // the members of the type. It is a deque on purpose: a late registration (a native module
    // builder binding a method of a class, meta::register_member_once) push_backs into it while
    // another thread may walk it - a vector that reallocates would move the Property objects and
    // leave a `Property const&` (meta::member, the readers below) dangling. push_back on a deque
    // never moves the elements it already holds.
    std::deque<Property> members;
    // int                 offset  = +0;
    int                 type_id = -1;
    AllocationStat      stat;
    int                 weakref_type_id = -1;
    int                 size = 0;
    bool                is_trivially_copyable = false;

    ValueDeleter deleter = nullptr;
    ValueCopier  copier  = nullptr;
    ValuePrinter printer = nullptr;
    ValueHash    hasher  = nullptr;
    ValueRef     ref     = nullptr;
    ValueAssign  assign  = nullptr;
};

// Process wide registry of the C++ types, shared by the threads: the map is only accessed
// under `mu` (get, find, new_type); the ClassMetadata nodes never move (unordered_map nodes are
// stable) and a type is registered once (its name and members are written under `mu`, by
// register_members, or by register_member / register_member_once). The members of a type may be
// added after it is published (a native module builder registers the methods of a class with
// .def<&T::m>): ClassMetadata::members is a deque, so a push_back does not move the members a
// reader holds a reference to. A reader that walks the members of a type concurrently with such a
// registration sees the new members at some point (no synchronisation: the registration is a
// startup time event, the members of a class are read afterwards)
struct TypeRegistry {
    std::atomic<bool>                      print_stats{false};
    std::unordered_map<int, ClassMetadata> id_to_meta;
    int                                    type_counter = int(ValueTypes::Max);
    mutable std::recursive_mutex           mu;

    static TypeRegistry& instance();

    // the metadata of a type id (made when missing)
    ClassMetadata& get(int id) {
        std::lock_guard<std::recursive_mutex> lock(mu);
        return id_to_meta[id];
    }
    // null when the type id is unknown
    ClassMetadata* find(int id) {
        std::lock_guard<std::recursive_mutex> lock(mu);
        auto it = id_to_meta.find(id);
        return it == id_to_meta.end() ? nullptr : &it->second;
    }
    // the deleter is written once, under the lock (values of the type are made after it)
    void set_deleter(int id, ValueDeleter deleter) {
        std::lock_guard<std::recursive_mutex> lock(mu);
        ClassMetadata& meta = id_to_meta[id];
        if (meta.deleter != deleter) {
            meta.deleter = deleter;
        }
    }
    int new_type() {
        std::lock_guard<std::recursive_mutex> lock(mu);
        int id = type_counter;
        type_counter += 1;
        id_to_meta[id].type_id = id;
        return id;
    }

    TypeRegistry();

    ~TypeRegistry();

    void dump(std::ostream& out);
};

inline int _new_type() { return TypeRegistry::instance().new_type(); }


template <typename T>
struct _type_id {
    static int id() {
        static int _id = _new_type();
        return _id;
    }
};

template <typename T>
int type_id() {
    return _type_id<T>::id();
}

// Generate a unique ID for a given type
int _register_type_once(int tid, const char* str);

template <typename T>
int _register_type_once(const char* str) {
    return _register_type_once(type_id<T>(), str);
}

// Insert a type name override
template <typename T>
void override_typename(const char* str) {
    auto tid         = type_id<T>();
    TypeRegistry& registry = TypeRegistry::instance();
    std::lock_guard<std::recursive_mutex> lock(registry.mu);
    registry.id_to_meta[tid].name = str;
}

// Insert a type name override
template <typename T>
const char* register_type(const char* str);

// Return the type name of a function
// You can specialize it to override
template <typename T>
const char* type_name() {
    TypeRegistry& registry = TypeRegistry::instance();
    {
        std::lock_guard<std::recursive_mutex> lock(registry.mu);
        auto result = registry.id_to_meta.find(type_id<T>());
        if (result != registry.id_to_meta.end() && result->second.name != "") {
            return (result->second).name.c_str();
        }
    }
    const char* name = typeid(T).name();
    return register_type<T>(name);
};

inline const char* type_name(int class_id) {
    TypeRegistry& registry = TypeRegistry::instance();
    std::lock_guard<std::recursive_mutex> lock(registry.mu);
    return registry.id_to_meta[class_id].name.c_str();
};

/*
template<typename ObjectT>
std::int8_t* member_address(ObjectT* value, Property const& member) {
    std::int8_t* mem = reinterpret_cast<std::int8_t*>((void*)value);
    std::int8_t* address = (mem + member.offset); 
    return address;
}*/

Property const& nomember();
Property const& member(int _typeid, std::string const& name);
Property const& member(int _typeid, int id);

std::tuple<int, int> member_id(int _typeid, std::string const& name);

// Low Level API to retrieve the classmeta
ClassMetadata& classmeta(int _typeid);


template<typename T>
ClassMetadata& classmeta();

template<typename Sig>
struct MemberRegister {
};

template<typename MemberT, typename ClassT>
struct MemberRegister<MemberT ClassT::*> {
    using MemberType =  MemberT;
    using ClassType =  ClassT;

    template<MemberT ClassT::*member>
    static Property& add(const char* name)
    {
        ClassMetadata& meta = classmeta<ClassT>();
    
        // auto prop = new ClassProperty<MemberT, ClassT>();
        auto prop = Property(name, type_id<MemberT>(), sizeof(MemberT));
        prop.impl_setattr = AttrAccessor<MemberT, ClassT, member>::setattr;
        prop.impl_getattr = AttrAccessor<MemberT, ClassT, member>::getattr;
        prop.impl_getattrref = AttrAccessor<MemberT, ClassT, member>::getattrref;
        // prop.type = type_id<MemberT>();
        // prop.name = name;
    
        meta.members.push_back(prop);
    
        return *meta.members.rbegin();
    }
};


template<auto method> 
struct ForwardAsValue {
    static Value fetch(void* obj);
};

template<typename ReturnT, typename ClassT, typename... Args>
struct MemberRegister<ReturnT(ClassT::*)(Args...)> {
    template<ReturnT(ClassT::*method)(Args...)>
    static Property& add(const char* name)
    {
        ClassMetadata& meta = classmeta<ClassT>();

        auto prop = Property(name, type_id<ReturnT(ClassT::*)(Args...)>(), sizeof(std::size_t));

        // probably cannot set a method
        // although we could allow for an override here
        // 
        prop.impl_setattr = nullptr;
        
        // 1. Make a free function from the method
        // 2. 
        prop.impl_getattr = ForwardAsValue<method>::fetch;
        prop.callable = true;
        meta.members.push_back(prop);
    
        return *meta.members.rbegin();
    }
};

template<typename ReturnT, typename ClassT, typename... Args>
struct MemberRegister<ReturnT(ClassT::*)(Args...) const> {
    template<ReturnT(ClassT::*method)(Args...) const>
    static Property& add(const char* name)
    {
        ClassMetadata& meta = classmeta<ClassT>();

        auto prop = Property(name, type_id<ReturnT(ClassT::*)(Args...) const>(), sizeof(std::size_t));

        // probably cannot set a method
        // although we could allow for an override here
        // 
        prop.impl_setattr = nullptr;
        
        // 1. Make a free function from the method
        // 2. 
        prop.impl_getattr = ForwardAsValue<method>::fetch;
        prop.callable = true;
        meta.members.push_back(prop);
    
        return *meta.members.rbegin();
    }
};


template<typename T>
struct ReflectionTrait {
    static int register_members() {
        return 0;
    }
};

template<auto Member>
Property register_member(const char* name) {
    return MemberRegister<decltype(Member)>::template add<Member>(name);
}

// Register a member of a type that is already registered (register_members<T> has run): the
// lookup and the push_back are under TypeRegistry::mu, so a late registration (a native module
// builder binding a method of a class) cannot register the same member twice. The members of the
// type are a deque, so the registration does not move the members another thread may hold a
// reference to. Registers nothing when the name is already a member.
template<auto Member>
Property register_member_once(int typeid_, const char* name) {
    TypeRegistry& registry = TypeRegistry::instance();
    std::lock_guard<std::recursive_mutex> lock(registry.mu);
    ClassMetadata& meta = registry.id_to_meta[typeid_];
    for (Property const& prop: meta.members) {
        if (prop.name == name) {
            return prop;
        }
    }
    return MemberRegister<decltype(Member)>::template add<Member>(name);
}



template<typename T>
int init_classmeta() {
    ClassMetadata& meta = classmeta(type_id<T>());
    meta.type_id = type_id<T>();
    meta.size = sizeof(T);
    meta.is_trivially_copyable = std::is_trivially_copyable<T>::value;
    
    if (std::is_pointer_v<T>) {
        meta.weakref_type_id = type_id<T>();
    } else {
        meta.weakref_type_id = type_id<T*>();
    }
    return 0;
}

// Registers the members of T exactly once.
// ReflectionTrait<T>::register_members() calls register_member<&T::x>, which
// itself calls classmeta<T>() -> register_members<T>(); a function-local static
// would be initialized recursively (recursive_init_error).
//  - `done` is published once every member is registered: the fast path
//  - other threads wait on the mutex while a thread registers the members
//  - the registering thread re-enters through the recursive mutex, `in_progress` stops it
template<typename T>
void register_members() {
    static std::atomic<bool>    done{false};
    static bool                 in_progress = false;
    static std::recursive_mutex mutex;

    if (done.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (done.load(std::memory_order_relaxed) || in_progress) {
        return;
    }
    in_progress = true;
    init_classmeta<T>();
    ReflectionTrait<T>::register_members();
    in_progress = false;
    done.store(true, std::memory_order_release);
}

// Insert a type name override
template <typename T>
const char* register_type(const char* str) {
    static int _ = _register_type_once<T>(str);
    register_members<T>();
    return str;
}


// High level API to retrive the classmeta
// register the members if not done already
template<typename T>
ClassMetadata& classmeta() {
    register_members<T>();
    return classmeta(type_id<T>());
}

template<typename T>
Property const& member(std::string const& name) {
    return member(type_id<T>(), name);
}

template<typename T>
Property const& member(int member_id) {
    return member(type_id<T>(), member_id);
}


void print(std::ostream& ss, int typeid_, std::int8_t const* data);



}

void metadata_init_names();

void track_static();

void register_globals();


}  // namespace lython

#endif
