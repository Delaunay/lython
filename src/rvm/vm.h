#pragma once

//
// Register based virtual machine (lua inspired)
//
// The VM executes prototypes produced by `rvm::Compiler` from lowered code
// (see lowering/anf.h). It is dynamically typed and does not need sema.
//
//  * 32-bit instructions, register machine (see opcodes.h)
//  * Each function has a constant table, nested prototypes and upvalue descriptors
//  * Closures capture variables through upvalues, open while the defining frame
//    is alive, closed (copied) when it returns
//  * Script to script calls do not recurse on the C++ stack
//  * Generators are coroutines: the suspended frame is kept by the generator object
//  * Exceptions are C++ exceptions (`ScriptError`) caught by the dispatch loop which
//    unwinds the script frames to the closest handler (like lua's longjmp)
//  * Mark & sweep garbage collector, only runs at safe points
//
// Usage
//
//    rvm::VM vm;
//    rvm::RunResult r = vm.run_source(code);   // parse + lower + compile + run
//

#include "rvm/opcodes.h"
#include "rvm/value.h"

#include <initializer_list>
#include <iosfwd>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

struct RunResult {
    bool        ok = true;
    std::string error;  // formatted traceback if the program raised
    TValue      value;
};

// Interned names used by the runtime
#define RVM_NAMES(X)          \
    X(__init__)               \
    X(__new__)                \
    X(__classcell__)          \
    X(__call__)               \
    X(__iter__)               \
    X(__next__)               \
    X(__len__)                \
    X(__bool__)               \
    X(__str__)                \
    X(__repr__)               \
    X(__format__)             \
    X(__hash__)               \
    X(__eq__)                 \
    X(__ne__)                 \
    X(__lt__)                 \
    X(__le__)                 \
    X(__gt__)                 \
    X(__ge__)                 \
    X(__contains__)           \
    X(__getitem__)            \
    X(__setitem__)            \
    X(__delitem__)            \
    X(__getattr__)            \
    X(__enter__)              \
    X(__exit__)               \
    X(__name__)               \
    X(__get__)                \
    X(__set__)                \
    X(__delete__)             \
    X(__set_name__)           \
    X(__init_subclass__)      \
    X(__package__)            \
    X(__all__)                \
    X(__class__)              \
    X(__dict__)               \
    X(__doc__)                \
    X(__match_args__)         \
    X(__neg__)                \
    X(__pos__)                \
    X(__invert__)             \
    X(__abs__)                \
    X(__index__)              \
    X(__int__)                \
    X(__float__)              \
    X(args)                   \
    X(value)                  \
    X(__main__)

struct Names {
#define X(name) String* name = nullptr;
    RVM_NAMES(X)
#undef X
};

struct Builtins {
    // builtin types
    Class* object      = nullptr;
    Class* type        = nullptr;
    Class* none        = nullptr;
    Class* boolean     = nullptr;
    Class* integer     = nullptr;
    Class* floating    = nullptr;
    Class* str         = nullptr;
    Class* list        = nullptr;
    Class* tuple       = nullptr;
    Class* dict        = nullptr;
    Class* set         = nullptr;
    Class* frozenset   = nullptr;
    Class* function    = nullptr;
    Class* native      = nullptr;
    Class* method      = nullptr;
    Class* generator   = nullptr;
    Class* iterator    = nullptr;
    Class* range       = nullptr;
    Class* dict_keys   = nullptr;
    Class* dict_values = nullptr;
    Class* dict_items  = nullptr;
    Class* mappingproxy = nullptr;
    Class* typealias    = nullptr;  // typing.TypeAliasType
    Class* typevar      = nullptr;
    Class* typevartuple = nullptr;
    Class* paramspec    = nullptr;
    Class* slice       = nullptr;
    Class* module      = nullptr;
    Class* property    = nullptr;
    Class* staticmethod = nullptr;
    Class* classmethod = nullptr;
    Class* super       = nullptr;
    Class* code        = nullptr;
    Class* cell        = nullptr;
    Class* complex     = nullptr;
    Class* bytes       = nullptr;
    Class* ellipsis    = nullptr;

    // exceptions
    Class* BaseException       = nullptr;
    Class* Exception           = nullptr;
    Class* ArithmeticError     = nullptr;
    Class* AssertionError      = nullptr;
    Class* AttributeError      = nullptr;
    Class* GeneratorExit       = nullptr;
    Class* ImportError         = nullptr;
    Class* ModuleNotFoundError = nullptr;
    Class* IndexError          = nullptr;
    Class* KeyError            = nullptr;
    Class* LookupError         = nullptr;
    Class* NameError           = nullptr;
    Class* NotImplementedError = nullptr;
    Class* OverflowError       = nullptr;
    Class* MemoryError         = nullptr;
    Class* RecursionError      = nullptr;
    Class* RuntimeError        = nullptr;
    Class* StopIteration       = nullptr;
    Class* TypeError           = nullptr;
    Class* UnboundLocalError   = nullptr;
    Class* ValueError          = nullptr;
    Class* ZeroDivisionError   = nullptr;
    Class* UnicodeEncodeError  = nullptr;
    Class* UnicodeDecodeError  = nullptr;
};

struct VM {
    VM();
    ~VM();

    VM(VM const&)            = delete;
    VM& operator=(VM const&) = delete;

    // Execution
    // ---------

    // parse, lower, compile and execute `code` as the module `__main__`
    RunResult run_source(std::string const& code, std::string const& filename = "<string>");

    // execute a compiled module prototype in the given module
    RunResult run_module(Proto* proto, Module* module);

    // Call any callable (reentrant)
    TValue call(TValue fn, CallArgs const& args);
    TValue call(TValue fn, std::initializer_list<TValue> args);

    // Generators
    //   returns false once the generator is exhausted
    // `thrown` (generator.throw / close) is raised where the generator is suspended
    bool resume(Generator* gen, TValue sent, TValue& out, TValue thrown = TValue::undef());

    // Configuration
    // -------------
    std::ostream*            out = nullptr;  // print() output, defaults to std::cout
    std::vector<std::string> path;           // import search path
    int                      max_depth = 1000;
    bool                     trace     = false;  // print executed instructions

    // Allocation
    // ----------
    template <typename T>
    T* alloc() {
        T* obj      = new T();
        obj->gcnext = gc_objects;
        gc_objects  = obj;
        gc_count += 1;
        if (gc_count >= gc_threshold) {
            gc_requested = true;
        }
        return obj;
    }

    String*  intern(std::string_view text);
    TValue   str(std::string_view text) { return TValue::object(intern(text)); }
    List*    new_list(std::vector<TValue> items = {});
    Tuple*   new_tuple(std::vector<TValue> items = {});
    Dict*    new_dict();
    Set*     new_set();
    Native*  new_native(std::string const& name, NativeFn fn, TValue self = TValue::undef());
    Class*   new_class(std::string const& name, std::vector<Class*> bases);
    // class statement / type(name, bases, ns): __qualname__ is taken out of the namespace
    void     set_class_qualname(Class* cls, Dict* ns);
    // name of the callee in the errors of DICTUPDATE (C = kind): `f()`, `__build_class__()`
    std::string keywords_owner(int kind, TValue fn);
    // a new class is complete: __set_name__ of its descriptors, then
    // super(cls, cls).__init_subclass__(**kwargs) (kwargs may be null)
    void     class_created(Class* cls, Dict* ns, Dict* kwargs);
    // the builtin `base` (list, dict, set, tuple, int) value of an instance of its user subclass
    // `cls`, made from args
    TValue   new_builtin_subclass(Class* base, Class* cls, CallArgs const& args);
    // a __new__ defined in python (not object's or a builtin's)
    bool     is_user_new(TValue const* new_);
    // the builtin types whose values can carry a user subclass (class S(str))
    bool is_subclassable(Class* c) const {
        return c == b.list || c == b.dict || c == b.set || c == b.tuple || c == b.integer || c == b.str ||
               c == b.bytes || c == b.floating || c == b.complex || c == b.frozenset;
    }
    // an exception instance has its args, like BaseException.__new__
    TValue   new_instance(Class* cls, CallArgs const& args);
    Module*  new_module(std::string const& name);
    Closure* new_closure(Proto* proto, Dict* globals);
    TValue   new_complex(double real, double imag);
    TValue   new_bytes(std::string data);
    // int from an arbitrary precision value (TValue::integer when it fits in int64)
    TValue   make_int(lython::BigInt const& value);
    TValue   ellipsis = TValue::none();  // the `...` singleton (rooted by the builtins dict)
    TValue   not_implemented = TValue::none();  // NotImplemented (rooted by the builtins dict)

    bool is_not_implemented(TValue const& v) const { return v.is_obj() && v.same(not_implemented); }

    // Object protocol (object.cpp)
    // ---------------
    Class* class_of(TValue v);
    bool   isinstance(TValue v, Class* cls);
    bool   issubclass(Class* cls, Class* base);
    bool   isinstance_any(TValue v, TValue classinfo);  // class or tuple of classes

    bool        truthy(TValue v);
    std::string repr(TValue v);
    std::string to_str(TValue v);
    std::string format(TValue v, std::string const& spec);
    std::string type_name(TValue v);

    std::size_t hash(TValue v);
    std::size_t user_hash(TValue method);  // calls a python __hash__, checks its result
    bool        equal(TValue a, TValue b);
    bool        less(TValue a, TValue b);

    TValue binop(OpCode op, TValue a, TValue b);
    TValue inplace(OpCode op, TValue a, TValue b);
    TValue unary(OpCode op, TValue a);
    TValue compare(OpCode op, TValue a, TValue b);
    bool   contains(TValue container, TValue item);

    TValue getattr(TValue obj, String* name);
    bool   try_getattr(TValue obj, String* name, TValue& out);
    void   setattr(TValue obj, String* name, TValue value);
    void   delattr(TValue obj, String* name);
    bool   set_function_attr(Closure* fn, String* name, TValue value, bool del);
    void   set_generator_name(Generator* gen, String* name, TValue value);
    bool   hasattr(TValue obj, String* name);

    // lookup an attribute on the class hierarchy (no binding)
    TValue* lookup(Class* cls, String* name);
    bool    user_special(TValue v, String* name, TValue& method);
    bool    user_compare(OpCode op, TValue a, TValue b, TValue& result);
    // the builtin value of a str, bytes, int, float or complex subclass instance
    TValue  plain(TValue v);
    bool    builtin_equal(TValue a, TValue b);  // equal() without the user __eq__ of subclasses
    TValue  builtin_compare(OpCode op, TValue a, TValue b);
    TValue  builtin_binop(OpCode op, TValue a, TValue b);
    bool    builtin_comparable(TValue self, TValue other);

    // object whose user overrides are ignored while its builtin dunder runs
    // (super().__getitem__(i) from an overridden __getitem__)
    GCObject* builtin_dunder_of = nullptr;
    // lookup a special method on the type of `v`, bound to `v`
    bool special(TValue v, String* name, TValue& method);

    TValue  getitem(TValue obj, TValue key);
    void    setitem(TValue obj, TValue key, TValue value);
    void    delitem(TValue obj, TValue key);
    int64_t len(TValue v);

    TValue iter(TValue v);
    bool   next(TValue it, TValue& out);
    // collect an iterable into a vector
    std::vector<TValue> to_vector(TValue iterable);
    Set*                to_set(TValue iterable);  // a new set of the items

    // Exceptions
    // ----------
    TValue              make_exception(Class* cls, std::string const& message);
    [[noreturn]] void   raise(Class* cls, std::string const& message);
    [[noreturn]] void   raise_value(TValue exception);
    std::string         format_exception(TValue exc);

    // Builtins
    // --------
    Builtins b;
    Names    names;
    Dict*    builtins = nullptr;
    Dict*    modules  = nullptr;

    // keywords: the keyword arguments the native accepts (see Native::keywords)
    void def(Class* cls, const char* name, NativeFn fn, const char* keywords = nullptr);
    void def(Dict* dict, const char* name, NativeFn fn, const char* keywords = nullptr);
    void def(const char* name, NativeFn fn, const char* keywords = nullptr) { def(builtins, name, fn, keywords); }

    // raise the TypeError of a call to `name` (qualified: `owner.name`) with keyword arguments
    // it does not accept
    void check_keywords(const char* keywords, std::string const& owner, std::string const& name,
                        CallArgs const& args);

    // Module import
    TValue import(std::string const& name, Dict* globals);
    TValue import_from(TValue module, String* name, Dict* globals);
    void   import_star(TValue module, Dict* target);
    std::string resolve_relative(std::string const& name, Dict* globals);

    // Garbage collector
    // -----------------
    void collect();
    // values protected from the collector (native code holding references)
    std::vector<TValue> pins;

    struct Stats {
        std::size_t collections = 0;
        std::size_t freed       = 0;
        std::size_t instructions = 0;
    } stats;

    std::size_t object_count() const { return gc_count; }

    // Disassembler
    void disassemble(Proto* proto, std::ostream& out, int depth = 0);

    // Internals
    // ---------
    struct Status {
        TValue value;
        bool   yielded = false;
    };

    Status run(std::size_t base);

    Frame* new_frame(Closure* cl);
    void   free_frame(Frame* frame);
    void   push_frame(Frame* frame);
    void   pop_frame();
    void   close_upvals(Frame* frame, int level);
    UpVal* find_upval(Frame* frame, int reg);

    void bind_args(Frame* frame, Closure* cl, CallArgs const& args);
    // prepare a frame for a script call; returns nullptr if `fn` is not a script callable
    Frame* prepare_call(TValue fn, CallArgs const& args, TValue& result, bool& done);

    void   build_mro(Class* cls);
    TValue bind(TValue attr, TValue self, Class* cls);

    std::string traceback_entry(Frame* frame);

    std::vector<Frame*>      frames;
    std::vector<Frame*>      frame_pool;
    std::vector<std::string> traceback;       // frames unwound by `last_exception`
    TValue                   last_exception = TValue::undef();
    std::vector<Proto*>      protos;  // compiled prototypes (rooted)
    std::unordered_map<std::string_view, String*> strings;

    GCObject*   gc_objects   = nullptr;
    std::size_t gc_count     = 0;
    std::size_t gc_threshold = 1 << 16;
    bool        gc_requested = false;
    int         nogc         = 0;  // > 0 when native code might hold unrooted values

    void mark_value(TValue const& v, std::vector<GCObject*>& gray);
    void mark_object(GCObject* obj, std::vector<GCObject*>& gray);
    void mark_table(HashTable& table, std::vector<GCObject*>& gray);
    void mark_frame(Frame* frame, std::vector<GCObject*>& gray);
    void traverse(GCObject* obj, std::vector<GCObject*>& gray);

    void init_builtins();  // builtins.cpp
};

// VM being executed by the current thread, used by the hash table key functions
VM*& current_vm();

struct NoGC {
    NoGC(VM& vm): vm(vm) { vm.nogc += 1; }
    ~NoGC() { vm.nogc -= 1; }
    VM& vm;
};

}  // namespace rvm
}  // namespace lython
