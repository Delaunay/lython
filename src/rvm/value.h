#pragma once

//
// Register VM: value & object model
//
// Lua inspired: a small tagged value (`TValue`) holding immediates
// (None, bool, int, float) inline and everything else as a pointer
// to a garbage collected object.
//

#include "rvm/coverage.h"  // Proto::cov, before this file: coverage.h does not include value.h

#include "buffer/bytearray.h"
#include "buffer/memoryview.h"
#include "utilities/bigint.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lython {
namespace rvm {

struct GCObject;
struct VM;
// declared here: an elaborated `struct Dict*` member of GCObject would find lython::Dict (the
// alias template of dtypes.h) with clang
struct Class;
struct Dict;

enum class VType : uint8_t
{
    Undef,  // unbound local (after `del x`), never visible to the user
    None,
    Bool,
    Int,
    Float,
    Obj,
};

struct TValue {
    VType type;
    union {
        bool      b;
        int64_t   i;
        double    f;
        GCObject* o;
    };

    TValue(): type(VType::None), i(0) {}

    static TValue none() { return TValue(); }
    static TValue undef() {
        TValue v;
        v.type = VType::Undef;
        return v;
    }
    static TValue boolean(bool value) {
        TValue v;
        v.type = VType::Bool;
        v.i    = 0;
        v.b    = value;
        return v;
    }
    static TValue integer(int64_t value) {
        TValue v;
        v.type = VType::Int;
        v.i    = value;
        return v;
    }
    static TValue number(double value) {
        TValue v;
        v.type = VType::Float;
        v.f    = value;
        return v;
    }
    static TValue object(GCObject* obj) {
        TValue v;
        v.type = VType::Obj;
        v.o    = obj;
        return v;
    }

    bool is_none() const { return type == VType::None; }
    bool is_undef() const { return type == VType::Undef; }
    bool is_bool() const { return type == VType::Bool; }
    bool is_int() const { return type == VType::Int; }
    bool is_float() const { return type == VType::Float; }
    bool is_obj() const { return type == VType::Obj; }

    // int or bool (bool is a subclass of int in python)
    bool    is_integral() const { return type == VType::Int || type == VType::Bool; }
    bool    is_number() const { return is_integral() || type == VType::Float; }
    int64_t as_int() const { return type == VType::Bool ? int64_t(b) : i; }
    double  as_float() const { return type == VType::Float ? f : double(as_int()); }

    template <typename T>
    bool is() const;

    template <typename T>
    T* as() const {
        return static_cast<T*>(o);
    }

    // identity (python `is`)
    bool same(TValue const& other) const;
};

// =============================================================================
// Objects
// =============================================================================

enum class ObjType : uint8_t
{
    String,
    List,
    Tuple,
    Dict,
    Set,
    Proto,
    Closure,
    UpVal,
    Native,
    BoundMethod,
    Class,
    Instance,
    Generator,
    Iterator,
    Slice,
    Range,
    Module,
    Property,
    StaticMethod,
    ClassMethod,
    Super,
    Complex,
    Bytes,
    Long,
    Ellipsis,
    DictView,
    MappingProxy,
    BoxedFloat,
    Traceback,
    Member,
    ByteArray,
    MemoryView,
    WeakRef,
};

struct GCObject {
    ObjType   kind;
    bool      marked = false;
    // its finalizer (__del__, the close() of a suspended generator) ran or is queued: it is never
    // called again, even when the object was resurrected (PEP 442)
    bool      finalized = false;
    GCObject* gcnext    = nullptr;

    // instances of a user subclass of a builtin type (class Stack(list)): the builtin
    // value with the user class and its attributes (self.x = ...)
    struct Class* subclass       = nullptr;
    struct Dict*  subclass_attrs = nullptr;

    GCObject(ObjType k): kind(k) {}
    virtual ~GCObject() = default;

    // the buffer protocol (buffer/buffer.h): the exporter of the memory of the object (bytearray,
    // a native array, a region shared with another VM...), null when it has none. memoryview(x)
    // and the functions taking bytes-like objects accept the objects that have one (bytes and
    // memoryview are handled by the VM)
    virtual buffer::Exporter* buffer_exporter() { return nullptr; }
};

#define RVM_OBJECT(Name)                                         \
    static constexpr ObjType type_kind = ObjType::Name;          \
    Name(): GCObject(ObjType::Name) {}

template <typename T>
bool TValue::is() const {
    return type == VType::Obj && o->kind == T::type_kind;
}

inline bool TValue::same(TValue const& other) const {
    if (type != other.type) {
        return false;
    }
    switch (type) {
    case VType::Undef:
    case VType::None: return true;
    case VType::Bool: return b == other.b;
    case VType::Int: return i == other.i;
    case VType::Float: return f == other.f;
    case VType::Obj: return o == other.o;
    }
    return false;
}

// Strings are interned (like lua), equal strings share the same object
struct String: public GCObject {
    RVM_OBJECT(String)

    std::string data;  // utf-8
    uint64_t    hash   = 0;
    int64_t     length = 0;  // number of code points
    bool        ascii  = true;
};

struct List: public GCObject {
    RVM_OBJECT(List)

    std::vector<TValue> items;
};

struct Tuple: public GCObject {
    RVM_OBJECT(Tuple)

    std::vector<TValue> items;
};

// the namespace of the class changed: its inline caches and the ones of its subclasses are
// invalid (Class::version_tag)
void class_changed(struct Class* cls);

// Insertion ordered hash table used by dict, set, instances and classes
struct HashTable {
    struct Entry {
        TValue key;
        TValue value;
        bool   alive = true;
    };

    HashTable() = default;
    explicit HashTable(bool python_set): python_set(python_set) {}

    // the namespace of a class: a change of its keys or values invalidates the inline caches
    // of the attributes of the class and of its subclasses (Class::version_tag)
    struct Owner {
        struct Class* cls = nullptr;
        Owner()           = default;
        explicit Owner(struct Class* cls): cls(cls) {}
        Owner(Owner const&) {}                                  // a copy is a plain table
        Owner& operator=(Owner const&) { return *this; }        // the table keeps its owner
    };
    explicit HashTable(Owner owner): owner(owner) {}
    Owner owner;

    std::vector<Entry> entries;
    // the tables of the dicts are python's compact dict: `entries` in insertion order (the dead
    // ones are erased keys, dropped by compact()), hashes[i] the hash of entries[i].key, and
    // `index` an open addressing table (python's probing) of 2^n slots holding the position of
    // an entry, empty_slot or dummy_slot (an erased key); empty until the first key
    std::vector<uint32_t> index;
    std::size_t           index_fill = 0;  // the slots of index used: live keys + dummies
    std::size_t           live       = 0;
    static constexpr uint32_t empty_slot = 0xFFFFFFFFu;
    static constexpr uint32_t dummy_slot = 0xFFFFFFFEu;

    // the tables of the sets are python's set table (Objects/setobject.c): entries[i] is the
    // slot i (the iteration order of python, the dead entries are the empty and the dummy
    // slots), hashes[i] the hash of its key (0 and -1 for the empty and dummy slots), the
    // keys are found by python's probing (no index); no slot yet: 8 empty slots
    bool                 python_set = false;
    std::vector<int64_t> hashes;
    std::size_t          fill   = 0;  // the slots used: live keys + dummies
    std::size_t          finger = 0;  // where set.pop() starts
    // bumped when the keys change (a key added or removed, the entries moved): a user __eq__
    // called by a lookup that changes the table restarts it
    // (an assigned table counts as a change: the inline caches of GETGLOBAL see it)
    struct Mutations {
        uint32_t value = 0;
        Mutations()    = default;
        Mutations(Mutations const& other): value(other.value) {}
        Mutations& operator=(Mutations const& other) {
            value = std::max(value, other.value) + 1;
            return *this;
        }
        Mutations& operator+=(uint32_t n) {
            value += n;
            return *this;
        }
        bool operator!=(uint32_t other) const { return value != other; }
        bool operator==(uint32_t other) const { return value == other; }
    };
    Mutations            mutations;

    TValue* find(TValue const& key);
    // dicts: the position of the key in entries, -1 when absent (or a set)
    long    index_of(TValue const& key);
    void    set(TValue const& key, TValue const& value);
    bool    erase(TValue const& key);
    void    clear();
    void    compact();

    std::size_t size() const { return live; }

    // python's set operations (python_set), hash: the python hash of the key
    long        set_lookup(TValue const& key, int64_t hash);  // the slot, -1: absent
    bool        set_add(TValue const& key, int64_t hash, TValue const& value);  // false: already in
    bool        set_discard(TValue const& key, int64_t hash);
    bool        set_pop(TValue& out);
    void        set_resize(std::size_t minused);
    void        set_reserve(std::size_t count);  // one resize before adding count keys
    void        set_merge(HashTable const& other);
    std::size_t set_slots() const { return entries.empty() ? 8 : entries.size(); }

private:
    void set_alloc(std::size_t size);
    void set_insert_clean(TValue const& key, int64_t hash, TValue const& value);

    // dict tables: the entry of the key (-1: absent), `slot` its slot in index
    long dict_lookup(TValue const& key, uint64_t hash, std::size_t& slot);
    // a key known to be absent
    void dict_insert(TValue const& key, uint64_t hash, TValue const& value);
    // index made again for the live entries (and `extra` more keys)
    void dict_reindex(std::size_t extra);
public:

    // Lookup by interned string, fast path for attributes
    TValue* find_str(String* key) { return find(TValue::object(key)); }
};

struct Dict: public GCObject {
    RVM_OBJECT(Dict)

    HashTable table;
    // unique in its VM (VM::new_dict): the dict of an inline cache of GETGLOBAL is recognized by it
    uint64_t  serial = 0;
};

struct Set: public GCObject {
    RVM_OBJECT(Set)

    HashTable table{true};
    bool      frozen = false;  // frozenset: immutable and hashable
    bool      hashed = false;  // the hash of a frozenset, computed once
    uint64_t  hash   = 0;
};

struct UpvalDesc {
    bool        instack = false;  // captures a register of the enclosing function
    uint16_t    index   = 0;      // register or upvalue index in the enclosing function
    std::string name;
};

// Function prototype, the result of the compilation of a function
// The source range of an instruction beyond its line (Proto::lines): the utf-8 byte columns
// of its start and end, the line of its end. Packed in 32 bits: 12 bits per column and 8 bits
// for the number of lines it spans; a column or span too large is unknown (no position)
struct Position {
    int col      = -1;
    int end_col  = -1;
    int end_line = -1;

    static constexpr uint32_t no_position = 0xffffffffu;
    static constexpr int      max_col     = 0xffe;
    static constexpr int      max_span    = 0xfe;

    static uint32_t pack(int line, int col, int end_line, int end_col) {
        int span = end_line - line;
        if (line <= 0 || col < 0 || end_col < 0 || col > max_col || end_col > max_col || span < 0 ||
            span > max_span) {
            return no_position;
        }
        return uint32_t(col) | (uint32_t(end_col) << 12) | (uint32_t(span) << 24);
    }
    // false when unknown
    static bool unpack(uint32_t packed, int line, Position& out) {
        if (packed == no_position) {
            return false;
        }
        out.col      = int(packed & 0xfff);
        out.end_col  = int((packed >> 12) & 0xfff);
        out.end_line = line + int(packed >> 24);
        return true;
    }
};

// a variable of an inlined list / set / dict comprehension: register `reg` holds `name` for
// the instructions [start, end), locals() lists it before the named register `slot`
struct CompLocal {
    int         reg   = 0;
    std::string name;
    int         start = 0;
    int         end   = 0;
    int         slot  = 0;
};

// The inline cache of an attribute instruction (GETATTR, SETATTR, SELF; Proto::caches): what the
// lookup of the attribute found in the class `cls` while its version_tag was `tag`
struct AttrCache {
    enum Kind : uint8_t
    {
        Empty,
        Absent,      // not in the class: the attribute of the instance (getattr), stored in the
                     // instance (setattr)
        ClassValue,  // a class attribute that is not a descriptor: the instance attribute first
        Method,      // a function of the class: bound to the instance, unless the instance has
                     // an attribute of this name
        Descriptor,  // a property or a slot (data descriptors): VM::bind / member_set
        Native,      // a native method of a builtin class (SELF)
    };
    struct Class* cls  = nullptr;
    uint64_t      tag  = 0;
    TValue        attr = TValue::undef();
    Kind          kind = Empty;
};

// The inline cache of GETGLOBAL / SETGLOBAL (Proto::global_caches): the position of the name in
// the entries of the globals (the dict whose serial is `globals`), or in the builtins (`builtins`)
// while the keys of the globals are the ones seen (version: HashTable::mutations)
struct GlobalCache {
    uint64_t globals  = 0;
    uint64_t builtins = 0;  // 0: the name is a global
    uint32_t version  = 0;
    uint32_t index    = 0;
};

struct Proto: public GCObject {
    RVM_OBJECT(Proto)

    std::string           name;
    std::string           qualname;  // python's __qualname__: C.m, f.<locals>.<lambda>
    std::string           source;
    std::vector<uint64_t> code;  // Instruction (rvm/opcodes.h)
    std::vector<int>      lines;
    // the columns of the expression of each instruction (python's co_positions), packed by
    // Position::pack (no_position when unknown)
    std::vector<uint32_t> positions;
    // the registers live at each instruction (the temporaries above are dead: their stale values
    // are not marked by the collector, see VM::mark_frame): the frame of a call, a suspended
    // generator, or a safe point is at the instruction pc - 1
    std::vector<uint16_t> live;
    // the registers of the temporaries of the lowering, [temp_base, temp_base + temp_count): named
    // registers reused by the temporaries of the statements, live only between their assignment
    // and their last use. temp_live: the temporaries live at each instruction (a bitset of
    // ceil(temp_count / 64) words per instruction, see compute_temp_liveness in compiler.cpp)
    int                   temp_base  = 0;
    int                   temp_count = 0;
    std::vector<uint64_t> temp_live;
    std::vector<TValue>   k;
    std::vector<Proto*>   protos;
    std::vector<UpvalDesc> upvals;

    // Signature
    //  registers: [posonly..., args..., kwonly..., *vararg, **kwarg, locals...]
    std::vector<String*> params;  // posonly + args + kwonly
    int                  nposonly    = 0;
    int                  nargs       = 0;  // posonly + args
    int                  nkwonly     = 0;
    bool                 has_vararg  = false;
    bool                 has_kwarg   = false;
    int                  vararg_reg  = -1;
    int                  kwarg_reg   = -1;

    int  maxstack      = 1;
    bool is_generator  = false;
    // with is_generator: 0 a generator, 1 a coroutine (async def), 2 an async generator
    uint8_t gen_kind   = 0;
    bool is_class_body = false;
    bool is_module     = false;
    // a module whose variables are names of the frame namespace, passed as argument (the code
    // of exec / eval, see CompileOptions::namespace_scope)
    bool uses_ns       = false;
    // the line of the def / class statement, 1 for a module (co_firstlineno)
    int  firstlineno   = 1;
    int  doc           = -1;  // index of the docstring in k, -1 if there is none (__doc__ is None)

    // debug information: name of each register holding a named variable
    std::vector<std::string> regnames;
    // the variables of the inlined comprehensions, named while the comprehension runs
    std::vector<CompLocal> comp_locals;
    // the inline caches of the instructions numbered by the compiler (get_cache)
    std::vector<AttrCache> caches;
    std::vector<GlobalCache> global_caches;
    // the coverage of the prototype: the branch table and the bitmap of the instructions, made
    // by the compiler only while VM::coverage is set (empty otherwise). The type is defined in
    // rvm/coverage.h, which includes this file: the code that reads it includes coverage.h too
    ProtoCoverage cov;
};

struct UpVal: public GCObject {
    RVM_OBJECT(UpVal)

    TValue* v = nullptr;  // points to the register while open, to `closed` once closed
    TValue  closed;
    UpVal*  next_open = nullptr;
    int     reg       = -1;

    bool is_open() const { return v != &closed; }
};

struct Class;

struct Closure: public GCObject {
    RVM_OBJECT(Closure)

    Proto*              proto = nullptr;
    std::vector<UpVal*> upvals;
    std::vector<TValue> defaults;
    Dict*               kwdefaults = nullptr;
    Dict*               annotations = nullptr;  // __annotations__ (created on first use)
    Dict*               globals    = nullptr;

    // writable function attributes: f.x = ... (created on first use), and the assigned
    // __name__, __qualname__, __doc__, __module__ (undef: the value derived from the proto)
    Dict*  dict     = nullptr;
    TValue name     = TValue::undef();
    TValue qualname = TValue::undef();
    TValue doc      = TValue::undef();
    TValue module   = TValue::undef();
    TValue type_params = TValue::undef();  // __type_params__ (undef: the empty tuple), def f[T]()
};

// Arguments of a call
struct CallArgs {
    TValue const* pos     = nullptr;
    int           npos    = 0;
    TValue const* kwnames = nullptr;  // the names (interned strings) of the nkw keywords
    TValue const* kw      = nullptr;
    int           nkw     = 0;

    TValue const& operator[](int i) const { return pos[i]; }
    int           size() const { return npos; }

    // look for a keyword argument
    TValue const* keyword(const char* name) const;
};

using NativeFn = TValue (*)(VM& vm, TValue self, CallArgs const& args);

struct Native: public GCObject {
    RVM_OBJECT(Native)

    std::string name;
    NativeFn    fn   = nullptr;
    TValue      self = TValue::undef();  // bound receiver

    // the keyword arguments the native accepts, checked before it is called:
    // nullptr: none, "*": any, else the names separated by spaces ("sep end file flush");
    // a "name:" prefix is the name the error message uses ("sort: key reverse" for sorted);
    // python's positional-or-keyword parameters come first, up to a `|` ("base exp mod=|":
    // `=` has a default, the names before a `/` are positional-only): given by keyword, they
    // are moved to their position before the call (VM::check_keywords)
    const char* keywords = nullptr;
    std::string owner;  // the class or module of a method, for the error messages (list.append)
    // a method of a builtin class (def(Class*)): python's method_descriptor or, for the type
    // slots (__init__, __add__, __len__, ...), wrapper_descriptor; bound: builtin method or
    // method-wrapper
    enum class Kind : uint8_t { Function, Method, Slot };
    Kind kind = Kind::Function;
    // bound to the value itself (the methods of object), not to the builtin value of an
    // instance of a user subclass of str, int... (VM::plain)
    bool raw_self = false;
    // the native of a classmethod: the class is its first argument (VM::check_keywords)
    bool class_first = false;
    // a method of a builtin class (def(Class*)): an unbound call checks the type of self
    // (`str.upper(1)` is a TypeError, VM::check_self)
    struct Class* owner_class = nullptr;
};

struct BoundMethod: public GCObject {
    RVM_OBJECT(BoundMethod)

    TValue self;
    TValue func;
};

struct Class: public GCObject {
    RVM_OBJECT(Class)

    std::string         name;
    std::string         qualname;  // __qualname__, empty: the name
    std::vector<Class*> bases;
    std::vector<Class*> mro;
    HashTable           dict{HashTable::Owner(this)};

    // builtin types: constructor used when the class is called
    NativeFn    ctor          = nullptr;
    const char* ctor_keywords = nullptr;  // the keywords the constructor accepts (see Native)
    bool     is_builtin = false;
    // a builtin class that can not be subclassed (bool, NoneType, function, the iterators...)
    bool     is_final = false;
    // the attribute hooks (Hook bits) defined by a user class of the mro: __getattribute__,
    // __setattr__, __delattr__ (the attribute access takes the slow path only when set)
    enum Hook : uint8_t { HookGetattribute = 1, HookSetattr = 2, HookDelattr = 4 };
    uint8_t  hooks = 0;

    // __slots__: the instances have no __dict__ when the class and its bases define __slots__
    // without '__dict__'; the slots of the instances (Instance::slots) are numbered from the
    // base classes, slot_base is the class of the mro adding the last slots (the layout)
    bool   is_abstract = false;  // __abstractmethods__ is not empty (abc), it has no instances
    bool   has_dict    = true;
    bool   has_weakref = true;
    int    nslots      = 0;
    Class* slot_base   = nullptr;

    // the class or a base defines __del__ (computed by the collector, valid while del_epoch is
    // VM::del_epoch)
    bool     has_del   = false;
    uint32_t del_epoch = 0;
    // __subclasses__(): the classes having this one as a direct base, held weakly (not traced:
    // the collector removes the subclasses it frees)
    std::vector<Class*> subclasses;
    // the inline caches of the attributes (AttrCache) are valid while version_tag is the tag
    // they saw; 0: invalid, a change of the namespace of the class or of a class of its mro
    // makes it 0 (with the tags of its subclasses), VM::class_tag gives it a new one
    uint64_t version_tag = 0;
};

// The C++ state of an instance of a class implemented by a native module (threads.Channel,
// threads.Thread): Instance::native. It is shared with the other VMs holding the same object when
// it is transferable (portable.h: a channel sent through a channel)
struct NativeState {
    virtual ~NativeState() = default;

    // the object of this state in `vm` (`self` is this state): a new instance of the class of
    // its module in that VM; undef when the state can not leave its VM
    virtual TValue wrap(VM& vm, std::shared_ptr<NativeState> const& self) { return TValue::undef(); }
};

struct Instance: public GCObject {
    RVM_OBJECT(Instance)

    Class*    cls = nullptr;
    HashTable attrs_;           // the attributes, until __dict__ is used
    Dict*     dict = nullptr;  // obj.__dict__ (the attributes from then on)
    // the values of the __slots__ (Member::index, undef: not set), allocated when one is first
    // set (a plain array: most instances have none)
    TValue*  slots  = nullptr;
    uint32_t nslots = 0;

    ~Instance() override { delete[] slots; }

    // exceptions: the state python keeps in the C struct (args, chaining, traceback), made
    // when first used (see VM::exc_state)
    std::unique_ptr<struct ExcState> exc;

    // the instances of the classes of native modules: their C++ state (null for the others)
    std::shared_ptr<NativeState> native;

    HashTable& attrs();
};

// The attributes of an exception that are not in its __dict__ (python's getset descriptors)
struct ExcState {
    TValue args             = TValue::undef();  // a tuple, undef: ()
    TValue cause            = TValue::none();   // __cause__
    TValue context          = TValue::none();   // __context__
    TValue traceback        = TValue::none();   // __traceback__: a Traceback or None
    bool   suppress_context = false;            // __suppress_context__
    // BaseExceptionGroup: message and exceptions (read only)
    TValue message    = TValue::undef();
    TValue exceptions = TValue::undef();
};

struct Handler {
    int pc;
    int reg;
    int depth;  // the size of Frame::handling when it was set up
};

// Activation record, each frame has its own registers so it can be
// suspended (generators/coroutines like lua)
struct Frame {
    Closure*             closure = nullptr;
    Proto*               proto   = nullptr;
    std::vector<TValue>  regs;
    int                  pc = 0;
    std::vector<Handler> handlers;
    // the exceptions being handled (python's exc_info) by the except / finally clauses this
    // frame is in, the last one is the __context__ of an exception raised now
    std::vector<TValue>  handling;
    UpVal*               open_upvals = nullptr;
    Dict*                ns          = nullptr;  // class body namespace
    // the namespace returned by a __prepare__ when it is not a dict (any mapping: the names
    // go through its __getitem__ / __setitem__ / __delitem__, ns is an unused dict)
    TValue               ns_mapping  = TValue::undef();
    Dict*                globals     = nullptr;
    int                  ret_reg     = -1;       // destination register in the caller
    TValue               ctor_self   = TValue::undef();  // __init__ frames return self
    struct Generator*    generator   = nullptr;
    int                  yield_reg   = -1;
    TValue               pending_throw = TValue::undef();  // generator.throw(): raised on resume
    // locals() of a function: the same dict, updated by every call (python's f_locals)
    struct Dict*         locals = nullptr;
    // the frame object of sys._getframe (made when first asked for, undef until then)
    TValue               object = TValue::undef();
};

enum class GenKind : uint8_t
{
    Generator      = 0,
    Coroutine      = 1,  // async def
    AsyncGenerator = 2,  // async def with yield
};

struct Generator: public GCObject {
    RVM_OBJECT(Generator)

    GenKind                gen_kind = GenKind::Generator;
    // the last suspension of an async generator was a `yield` (not an `await` forwarding a
    // value to the event loop): CPython's _PyAsyncGenWrappedValue
    bool                   async_yield      = false;
    bool                   ag_running_async = false;  // an asend() / athrow() is in progress
    bool                   ag_closed        = false;

    std::unique_ptr<Frame> frame;
    bool                   started  = false;
    bool                   running  = false;
    bool                   finished = false;
    TValue                 retval;
    // PEP 380: the iterator `yield from` delegates to (undef when none, gi_yieldfrom)
    TValue                 yieldfrom = TValue::undef();
    // throw() made the sub iterator return: the value sent to the generator is the result of
    // `yield from` (__builtin_yield_from returns it instead of stepping the sub iterator)
    bool                   yieldfrom_returned = false;
    TValue                 name;      // __name__ / __qualname__: the function's ones at the call
    TValue                 qualname;
};

enum class IterKind : uint8_t
{
    Seq,  // list, tuple, str (index based)
    Range,
    Table,          // dict keys / set
    TableReversed,  // reversed(dict / dict view / mappingproxy)
    Enumerate,
    Zip,
    Map,
    Filter,
    Reversed,
    Callable,  // iter(callable, sentinel)
    LongRange,  // range beyond the fast path: subs = {next value, step, remaining count}
    // the awaitables of the coroutines (src/rvm/coroutine.cpp)
    CoroWrapper,  // coro.__await__(): source = the coroutine
    ASend,        // agen.asend(v) / __anext__(): source = agen, fn = v, index = state
    AThrow,       // agen.athrow(...) / aclose(): source = agen, fn = exception (undef: aclose),
                  // subs = the arguments of athrow, index = state
    ANext,        // anext(ait, default): source = ait.__anext__(), fn = default,
                  // subs = {its awaitable iterator} once started
};

struct Iterator: public GCObject {
    RVM_OBJECT(Iterator)

    IterKind            iter_kind = IterKind::Seq;
    TValue              source;
    TValue              fn;
    std::vector<TValue> subs;
    int64_t             index = 0;
    int64_t             stop  = 0;
    int64_t             step  = 1;
};

struct Slice: public GCObject {
    RVM_OBJECT(Slice)

    TValue start;
    TValue stop;
    TValue step;
};

// dict.keys() / values() / items(): a live view of the dict
struct DictView: public GCObject {
    RVM_OBJECT(DictView)

    struct Dict* dict = nullptr;
    int          mode = 0;  // 0: keys, 1: values, 2: items (the IterKind::Table step)
};

// C.__dict__ / view.mapping: a read only live view of the namespace of a class or of a dict
struct MappingProxy: public GCObject {
    RVM_OBJECT(MappingProxy)

    struct Class* cls  = nullptr;  // either the class
    struct Dict*  dict = nullptr;  // or the dict

    HashTable& table();
    TValue     source() const;  // the object iterated (Class or Dict)
};

// the values of a range beyond the fast path
struct BigRange {
    lython::BigInt start;
    lython::BigInt stop;
    lython::BigInt step;
    lython::BigInt length;
};

struct Range: public GCObject {
    RVM_OBJECT(Range)

    // fast path: start, stop and step are below fast_limit in magnitude so length(), r[i],
    // `x in r` and the iteration (index + step) can not overflow int64; else `big` holds the
    // values (VM::new_range chooses)
    static constexpr int64_t fast_limit = int64_t(1) << 61;

    int64_t start = 0;
    int64_t stop  = 0;
    int64_t step  = 1;

    std::unique_ptr<BigRange> big;

    // fast path only
    int64_t length() const {
        if (step > 0 && start < stop) {
            return (stop - start + step - 1) / step;
        }
        if (step < 0 && start > stop) {
            return (start - stop - step - 1) / (-step);
        }
        return 0;
    }
};

struct Module: public GCObject {
    RVM_OBJECT(Module)

    std::string name;
    Dict*       globals = nullptr;
};

// python's traceback object: an entry per frame an exception went through, the outermost
// first (tb_next goes toward the frame that raised)
struct Traceback: public GCObject {
    RVM_OBJECT(Traceback)

    TValue        next    = TValue::none();  // tb_next
    struct Proto* proto   = nullptr;         // the code of the frame
    struct Dict*  globals = nullptr;
    int           lineno  = -1;              // tb_lineno
    int           lasti   = 0;               // tb_lasti: the instruction
    TValue        frame   = TValue::undef(); // tb_frame, made when first read
};

struct Property: public GCObject {
    RVM_OBJECT(Property)

    TValue fget;
    TValue fset;
    TValue fdel;
    TValue doc = TValue::none();  // property(doc=...), else the __doc__ of fget
};

// a slot of __slots__ (python's member_descriptor): C.x of class C: __slots__ = ("x",)
struct Member: public GCObject {
    RVM_OBJECT(Member)

    struct Class* owner = nullptr;
    String*       name  = nullptr;
    int           index = 0;  // in Instance::slots
};

struct StaticMethod: public GCObject {
    RVM_OBJECT(StaticMethod)

    TValue fn;
};

struct ClassMethod: public GCObject {
    RVM_OBJECT(ClassMethod)

    TValue fn;
};

struct Super: public GCObject {
    RVM_OBJECT(Super)

    Class* start = nullptr;  // lookup starts after this class in the mro of self
    TValue self;
};

// complex number
struct Complex: public GCObject {
    RVM_OBJECT(Complex)

    double real = 0;
    double imag = 0;
};

// immutable byte string
struct Bytes: public GCObject {
    RVM_OBJECT(Bytes)

    std::string data;
};

// mutable byte string, a thin wrapper of buffer::ByteArray (the export counts of the memoryviews
// are in it)
struct ByteArray: public GCObject {
    RVM_OBJECT(ByteArray)

    buffer::ByteArray data;

    buffer::Exporter* buffer_exporter() override { return &data; }
};

// a view of the memory of a bytes-like object: buffer::MemoryView and the object it views (`obj`,
// keeps the exporter alive; None for the memory of the host, kept alive by the view's keepalive).
// The export of the view is released by release(), or by the collector when the view is
// unreachable (see VM::collect and VM::release_unreachable_views)
struct MemoryView: public GCObject {
    RVM_OBJECT(MemoryView)

    buffer::MemoryView view;
    TValue             obj = TValue::none();
};

// weakref.ref(obj, callback): `referent` is not traced, the collector sets it to null when the
// object is freed (VM::weakrefs lists the references of each object) and queues the callback
// (called with the reference at the next safe point, when the reference itself is alive)
struct WeakRef: public GCObject {
    RVM_OBJECT(WeakRef)

    GCObject* referent = nullptr;  // null: dead
    TValue    callback = TValue::none();
    int64_t   hash     = 0;  // hash(ref): the hash of the referent, kept after its death
    bool      hashed   = false;
};

// arbitrary precision int, its class is `int`
// Invariant: the value never fits in an int64 (those are TValue::integer), except for the
// instances of a user subclass of int (class I(int)), boxed to carry the class
struct Long: public GCObject {
    RVM_OBJECT(Long)

    lython::BigInt value;
};

// a float carrying a user subclass of float (class F(float)): floats are immediate values
struct BoxedFloat: public GCObject {
    RVM_OBJECT(BoxedFloat)

    double value = 0;
};

// `...` singleton
struct Ellipsis: public GCObject {
    RVM_OBJECT(Ellipsis)
};

// a builtin value without attributes of its own (generic_getattr): its attributes are the
// natives of its class (VM::method_lookup)
inline bool is_plain_builtin(TValue const& v) {
    if (!v.is_obj()) {
        return !v.is_undef();
    }
    if (v.o->subclass != nullptr) {
        return false;
    }
    switch (v.o->kind) {
    case ObjType::String:
    case ObjType::List:
    case ObjType::Tuple:
    case ObjType::Dict:
    case ObjType::Set:
    case ObjType::Bytes:
    case ObjType::ByteArray: return true;
    default: return false;
    }
}

inline HashTable& Instance::attrs() { return dict != nullptr ? dict->table : attrs_; }
inline HashTable& MappingProxy::table() { return cls != nullptr ? cls->dict : dict->table; }
inline TValue     MappingProxy::source() const {
    return cls != nullptr ? TValue::object(cls) : TValue::object(dict);
}

#undef RVM_OBJECT

// Script level exception, thrown as a C++ exception
// it unwinds the native stack until the VM finds a handler
struct ScriptError {
    TValue exception;
    // a re-raise (bare `raise`, the end of a finally clause): the context is left untouched
    bool reraise = false;
};

}  // namespace rvm
}  // namespace lython
