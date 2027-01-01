//
// Weak references, finalizers and the end of a VM (see VM::weakrefs in vm.h):
//
//  * weakref.ref (the builtin class ReferenceType): WeakRef objects, the collector clears them
//    when their object is freed and queues their callbacks
//  * __del__ of the user classes and the close() of the suspended generators (PEP 442: called
//    once, an object resurrected by its finalizer survives)
//  * VM::shutdown: atexit, then the finalizers of the objects left (python's Py_FinalizeEx)
//  * the native modules _weakref, gc and atexit
//
// The collector never runs python code: the finalizers and callbacks it queues are called by
// run_finalizers() at the next safe point of the interpreter, on the thread of the VM. Unlike
// CPython's reference counting, an object is only finalized by a collection (gc.collect(), or
// an automatic one when enough objects were allocated), not when its last reference goes away.
//

#include "rvm/object.h"
#include "rvm/vm.h"

#include <algorithm>
#include <unordered_set>

namespace lython {
namespace rvm {

namespace {

TValue obj(GCObject* o) { return TValue::object(o); }

void expect_args(VM& vm, CallArgs const& args, int min, int max, const char* name) {
    if (args.nkw > 0) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes no keyword arguments");
    }
    if (args.npos < min || args.npos > max) {
        std::string expected = min == max ? std::to_string(min) : (args.npos < min ? "at least " + std::to_string(min)
                                                                                   : "at most " + std::to_string(max));
        vm.raise(vm.b.TypeError, std::string(name) + "() takes " + expected + " argument" +
                                     (args.npos < min ? (min == 1 ? "" : "s") : (max == 1 ? "" : "s")) + " (" +
                                     std::to_string(args.npos) + " given)");
    }
}

}  // namespace

// =============================================================================
// Finalizers
// =============================================================================

Class* VM::finalizer_class(GCObject* o) {
    if (o->kind == ObjType::Instance) {
        return static_cast<Instance*>(o)->cls;
    }
    return o->subclass;
}

bool VM::class_has_del(Class* cls) {
    if (cls->del_epoch != del_epoch) {
        cls->has_del = false;
        for (Class* c: cls->mro) {
            if (!c->is_builtin && c->dict.find_str(names.__del__) != nullptr) {
                cls->has_del = true;
                break;
            }
        }
        cls->del_epoch = del_epoch;
    }
    return cls->has_del;
}

bool VM::needs_finalizer(GCObject* o) {
    if (o->kind == ObjType::Generator) {
        // a generator suspended in a try / with block: close() runs its finally blocks (the
        // async generators are finalized by their event loop: asyncio's shutdown_asyncgens)
        // a coroutine never awaited: python warns (RuntimeWarning)
        Generator* gen = static_cast<Generator*>(o);
        if (gen->gen_kind == GenKind::Coroutine && !gen->started && !gen->finished) {
            return true;
        }
        return gen->gen_kind != GenKind::AsyncGenerator && gen->started && !gen->finished && !gen->running &&
               gen->frame && (!gen->frame->handlers.empty() || !gen->yieldfrom.is_undef());
    }
    Class* cls = finalizer_class(o);
    return cls != nullptr && class_has_del(cls);
}

void VM::write_unraisable(TValue exc, TValue object, std::string const& where) {
    NoGC        guard(*this);
    std::string text = where;
    if (!object.is_undef()) {
        try {
            text += ": " + repr(object);
        } catch (ScriptError&) {
            text += ": <object repr() failed>";
        }
    }
    text += "\n";
    try {
        text += format_uncaught(exc);
    } catch (ScriptError&) {
        text += type_name(exc) + "\n";
    }
    TValue file = sys_attr("stderr");
    if (file.is_none()) {
        return;
    }
    try {
        if (file.is_undef()) {
            *err << text;
        } else {
            write_to(file, text);
        }
    } catch (ScriptError&) {
        *err << text;
    }
}

void VM::run_finalizers() {
    if (finalizing || nogc > 0 || !has_pending_finalizers()) {
        return;
    }
    finalizing = true;
    struct Reset {
        VM& vm;
        ~Reset() { vm.finalizing = false; }
    } reset{*this};

    // the exception being raised is not the context of the exceptions of the finalizers
    TValue saved_exception = last_exception;
    TValue saved_traceback = traceback;
    Frame* saved_tb_frame  = traceback_frame;
    Pin    saved(*this, {saved_exception, saved_traceback});

    while (has_pending_finalizers()) {
        std::vector<TValue> objects;
        std::vector<TValue> callbacks;
        objects.swap(finalize_queue);
        callbacks.swap(weak_callbacks);
        PinVector pin_objects(*this, objects);
        PinVector pin_callbacks(*this, callbacks);

        for (TValue const& o: objects) {
            if (o.is<Generator>()) {
                Generator* gen = o.as<Generator>();
                try {
                    if (gen->gen_kind == GenKind::Coroutine && !gen->started) {
                        gen->finished   = true;
                        TValue qualname = gen->qualname.is<String>() ? gen->qualname : gen->name;
                        warn(b.RuntimeWarning, "coroutine '" + (qualname.is<String>() ? qualname.as<String>()->data : std::string("?")) +
                                                   "' was never awaited");
                    } else {
                        gen_close(*this, gen);
                    }
                } catch (ScriptError& e) {
                    write_unraisable(e.exception, o);
                } catch (LimitError const&) {
                    // the limits are off for the end of the program (VM::shutdown): a finalizer
                    // that runs into one is not reported, the program is over
                }
                continue;
            }
            Class*  cls = finalizer_class(o.o);
            TValue* del = cls != nullptr ? lookup(cls, names.__del__) : nullptr;
            if (del == nullptr) {
                continue;
            }
            TValue fn = *del;
            Pin    pin(*this, {fn});
            try {
                pin.add(bind(fn, o, cls));
                call_rooted(pin[1], CallArgs());
            } catch (ScriptError& e) {
                write_unraisable(e.exception, fn);
            } catch (LimitError const&) {
                // the limits are off for the end of the program (VM::shutdown): a `__del__` that
                // runs into one is not reported, the program is over
            }
        }
        // the callbacks of the references to the same object: the last made first (python)
        for (std::size_t i = 0; i + 1 < callbacks.size(); i += 2) {
            try {
                call_rooted(callbacks[i], {callbacks[i + 1]});
            } catch (ScriptError& e) {
                write_unraisable(e.exception, callbacks[i]);
            } catch (LimitError const&) {
                // the limits are off for the end of the program (VM::shutdown)
            }
        }
    }
    last_exception  = saved_exception;
    traceback       = saved_traceback;
    traceback_frame = saved_tb_frame;
}

std::size_t VM::full_collect() {
    std::size_t freed = stats.freed;
    // the finalized objects are freed by the next collection, their references cleared then
    for (int round = 0; round < 4; round++) {
        collect();
        if (!has_pending_finalizers()) {
            break;
        }
        run_finalizers();
        if (has_pending_finalizers()) {
            break;  // they can not run here
        }
    }
    return stats.freed - freed;
}

static void run_atexit(VM& vm) {
    if (vm.atexit_handlers == nullptr) {
        return;
    }
    // the last registered first; the functions registered meanwhile are dropped (python)
    std::vector<TValue> handlers;
    handlers.swap(vm.atexit_handlers->items);
    PinVector pin(vm, handlers);
    for (std::size_t i = handlers.size(); i-- > 0;) {
        Tuple* t      = handlers[i].as<Tuple>();
        TValue fn     = t->items[0];
        Dict*  kwargs = t->items[2].is<Dict>() ? t->items[2].as<Dict>() : nullptr;
        try {
            vm.call_kwargs(fn, t->items[1].as<Tuple>()->items, kwargs);
        } catch (ScriptError& e) {
            vm.write_unraisable(e.exception, fn, "Exception ignored in atexit callback");
        } catch (LimitError const&) {
            // the limits are off for the end of the program (VM::shutdown): nothing to report
        }
    }
    vm.atexit_handlers->items.clear();
}

void VM::shutdown() {
    if (shut_down) {
        return;
    }
    shut_down = true;
    if (!frames.empty() || nogc > 0) {
        return;  // destroyed while it runs (by its host): no python code
    }
    // the atexit functions and the finalizers are python code of a program that is over: a limit
    // that stopped its run must not throw out of them (a `__del__` that loops would take the host
    // down with it), but a `__del__` that loops for ever must not hang the host either. The phase
    // below runs under a small budget and a short deadline of its own (shutdown_budget):
    // whatever it runs into throws a LimitError, which run_atexit and the rounds below catch and
    // give up on (weakref.cpp). limits_off is set only once the phase is over, for the rest of
    // this VM (run_source turns the limits of the next program of the VM on again)
    shutdown_budget = step_limited ? finalizer_steps : 0;
    shutdown_deadline = std::chrono::steady_clock::now() +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(finalizer_seconds));
    VM* previous = current_vm();
    current_vm() = this;
    struct Restore {
        VM* previous;
        ~Restore() { current_vm() = previous; }
    } restore{previous};

    run_atexit(*this);
    full_collect();

    // the objects still alive with a finalizer (python clears the modules at exit): by rounds, the
    // objects that no other object waiting for its finalizer references first (a TextIOWrapper
    // closes its buffer and file before they are finalized), the oldest first; a cycle of them in
    // allocation order
    std::unordered_set<GCObject*> module_dicts;
    for (auto& e: modules->table.entries) {
        if (e.alive && e.value.is<Module>()) {
            module_dicts.insert(e.value.as<Module>()->globals);
        }
    }
    for (int round = 0; round < 64; round++) {
        std::vector<GCObject*> pending;
        for (GCObject* o = gc_objects; o != nullptr; o = o->gcnext) {
            if (!o->finalized && needs_finalizer(o)) {
                pending.push_back(o);
            }
        }
        if (pending.empty()) {
            break;
        }
        std::reverse(pending.begin(), pending.end());

        // what the objects own: the classes, functions and modules are not followed (everything
        // reaches everything through them: a method's globals, sys.modules), nor the generator
        // of a frame (itself)
        std::vector<GCObject*> gray;
        auto own = [&](GCObject* o) {
            switch (o->kind) {
            case ObjType::Class:
            case ObjType::Module:
            case ObjType::Closure:
            case ObjType::Proto:
            case ObjType::Native: break;
            case ObjType::Dict:
                if (module_dicts.count(o) == 0) {
                    traverse(o, gray);
                }
                break;
            case ObjType::Generator: {
                Generator* gen = static_cast<Generator*>(o);
                if (gen->frame) {
                    for (TValue const& v: gen->frame->regs) {
                        mark_value(v, gray);
                    }
                }
                break;
            }
            default: traverse(o, gray);
            }
        };
        for (GCObject* o: pending) {
            own(o);
        }
        while (!gray.empty()) {
            GCObject* o = gray.back();
            gray.pop_back();
            own(o);
        }
        std::vector<GCObject*> first;
        for (GCObject* o: pending) {
            if (!o->marked) {
                first.push_back(o);
            }
        }
        for (GCObject* o = gc_objects; o != nullptr; o = o->gcnext) {
            o->marked = false;
        }
        if (first.empty()) {
            first = pending;
        }
        for (GCObject* o: first) {
            o->finalized = true;
            finalize_queue.push_back(obj(o));
        }
        run_finalizers();
        if (has_pending_finalizers()) {
            break;
        }
    }
    full_collect();
    // the phase of the end of the program is over: the limits are off for the rest of this VM, so
    // the objects the host still holds are not limited any more (run_source turns the limits of
    // the next program of the VM on again)
    limits_off = true;
}

// =============================================================================
// Weak references
// =============================================================================

bool VM::weakrefable(TValue v) {
    if (!v.is_obj()) {
        return false;
    }
    GCObject* o = v.o;
    switch (o->kind) {
    case ObjType::Instance: {
        Class* cls = static_cast<Instance*>(o)->cls;
        return !cls->is_builtin && cls->has_weakref;
    }
    case ObjType::Closure:
    case ObjType::Native:
    case ObjType::BoundMethod:
    case ObjType::Class:
    case ObjType::Module:
    case ObjType::Generator:
    case ObjType::Set:
    case ObjType::MemoryView:
    case ObjType::Proto: return true;
    // the variable size objects of python have no room for the reference list, even in a subclass
    case ObjType::Long:
    case ObjType::Tuple:
    case ObjType::Bytes: return false;
    default: return o->subclass != nullptr && o->subclass->has_weakref;
    }
}

TValue VM::new_weakref(Class* cls, TValue target, TValue callback) {
    if (!weakrefable(target)) {
        // python names its builtin types with their module (weakref.ReferenceType)
        std::string name = target.is<WeakRef>() && target.o->subclass == nullptr ? "weakref.ReferenceType"
                                                                                 : type_name(target);
        raise(b.TypeError, "cannot create weak reference to '" + name + "' object");
    }
    std::vector<WeakRef*>& refs = weakrefs[target.o];
    // python shares the plain reference without callback
    if (cls == b.weakref && callback.is_none()) {
        for (WeakRef* ref: refs) {
            if (ref->subclass == nullptr && ref->callback.is_none()) {
                return obj(ref);
            }
        }
    }
    WeakRef* ref  = alloc<WeakRef>();
    ref->referent = target.o;
    ref->callback = callback;
    if (cls != b.weakref) {
        ref->subclass = cls;
    }
    // the plain references first, like python's list (getweakrefs)
    if (cls == b.weakref && callback.is_none()) {
        refs.insert(refs.begin(), ref);
    } else {
        refs.push_back(ref);
    }
    return obj(ref);
}

void VM::link_subclass(Class* cls) {
    for (Class* base: cls->bases) {
        base->subclasses.push_back(cls);
    }
}

void VM::unlink_subclass(Class* cls) {
    for (Class* base: cls->bases) {
        auto& subs = base->subclasses;
        subs.erase(std::remove(subs.begin(), subs.end(), cls), subs.end());
    }
}

namespace {

// the receiver of a method of weakref (bound, or the first argument of the unbound method) and
// the other arguments (`nmin`..`nmax` of them)
struct Receiver {
    WeakRef*      self = nullptr;
    TValue        value;
    TValue const* rest  = nullptr;
    int           nrest = 0;
};

Receiver weakref_receiver(VM& vm, TValue bound, CallArgs const& args, const char* name, int nmin, int nmax) {
    Receiver r;
    if (bound.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError,
                     std::string("descriptor '") + name + "' of 'weakref.ReferenceType' object needs an argument");
        }
        r.value = args[0];
        r.rest  = args.pos + 1;
        r.nrest = args.npos - 1;
    } else {
        r.value = bound;
        r.rest  = args.pos;
        r.nrest = args.npos;
    }
    if (!r.value.is<WeakRef>()) {
        vm.raise(vm.b.TypeError, std::string("descriptor '") + name +
                                     "' for 'weakref.ReferenceType' objects doesn't apply to a '" +
                                     vm.type_name(r.value) + "' object");
    }
    if (args.nkw > 0) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes no keyword arguments");
    }
    if (r.nrest < nmin || r.nrest > nmax) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes " +
                                     (nmin == nmax ? "exactly " + std::to_string(nmin)
                                                   : (r.nrest < nmin ? "at least " + std::to_string(nmin)
                                                                     : "at most " + std::to_string(nmax))) +
                                     " argument" + ((r.nrest < nmin ? nmin : nmax) == 1 ? "" : "s") + " (" +
                                     std::to_string(r.nrest) + " given)");
    }
    r.self = r.value.as<WeakRef>();
    return r;
}

// ref(obj[, callback])
TValue ctor_weakref(VM& vm, TValue, CallArgs const& args) {
    if (args.nkw > 0) {
        vm.raise(vm.b.TypeError, "ref() takes no keyword arguments");
    }
    if (args.npos < 1 || args.npos > 2) {
        vm.raise(vm.b.TypeError,
                 "__new__ expected " + std::string(args.npos < 1 ? "at least 1 argument" : "at most 2 arguments") +
                     ", got " + std::to_string(args.npos));
    }
    return vm.new_weakref(vm.b.weakref, args[0], args.npos > 1 ? args[1] : TValue::none());
}

// ref.__init__(self, obj[, callback]): __new__ did everything
TValue weakref_init(VM& vm, TValue bound, CallArgs const& args) {
    weakref_receiver(vm, bound, args, "__init__", 1, 2);
    return TValue::none();
}

TValue weakref_call(VM& vm, TValue bound, CallArgs const& args) {
    Receiver r = weakref_receiver(vm, bound, args, "__call__", 0, 0);
    return r.self->referent != nullptr ? obj(r.self->referent) : TValue::none();
}

TValue weakref_callback(VM& vm, TValue bound, CallArgs const& args) {
    return weakref_receiver(vm, bound, args, "__callback__", 0, 0).self->callback;
}

// the builtin hash and == of the references (VM::hash, VM::builtin_equal), not the ones of a
// subclass (WeakMethod's __eq__ calls ref.__eq__)
TValue weakref_hash(VM& vm, TValue bound, CallArgs const& args) {
    Receiver r = weakref_receiver(vm, bound, args, "__hash__", 0, 0);
    if (!r.self->hashed) {
        if (r.self->referent == nullptr) {
            vm.raise(vm.b.TypeError, "weak object has gone away");
        }
        r.self->hash   = int64_t(vm.hash(obj(r.self->referent)));
        r.self->hashed = true;
    }
    return TValue::integer(r.self->hash);
}

template <bool Eq>
TValue weakref_eq(VM& vm, TValue bound, CallArgs const& args) {
    Receiver r = weakref_receiver(vm, bound, args, Eq ? "__eq__" : "__ne__", 1, 1);
    if (!r.rest[0].is<WeakRef>()) {
        return vm.not_implemented;
    }
    return TValue::boolean(vm.builtin_equal(r.value, r.rest[0]) == Eq);
}

TValue weakref_repr(VM& vm, TValue bound, CallArgs const& args) {
    Receiver r = weakref_receiver(vm, bound, args, "__repr__", 0, 0);
    TValue   v = r.value;
    if (v.o->subclass != nullptr) {
        // the builtin repr (VM::repr would call the user __repr__)
        Class* saved      = v.o->subclass;
        v.o->subclass     = nullptr;
        std::string text;
        try {
            text = vm.repr(v);
        } catch (...) {
            v.o->subclass = saved;
            throw;
        }
        v.o->subclass = saved;
        return vm.str(text);
    }
    return vm.str(vm.repr(v));
}

// =============================================================================
// _weakref
// =============================================================================

TValue weakref_getweakrefcount(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "getweakrefcount");
    if (!args[0].is_obj()) {
        return TValue::integer(0);
    }
    auto it = vm.weakrefs.find(args[0].o);
    return TValue::integer(it == vm.weakrefs.end() ? 0 : int64_t(it->second.size()));
}

TValue weakref_getweakrefs(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "getweakrefs");
    std::vector<TValue> refs;
    if (args[0].is_obj()) {
        auto it = vm.weakrefs.find(args[0].o);
        if (it != vm.weakrefs.end()) {
            for (WeakRef* ref: it->second) {
                refs.push_back(obj(ref));
            }
        }
    }
    return obj(vm.new_list(std::move(refs)));
}

// the traceback of an exception on sys.stderr (python's sys.excepthook, not in the VM)
TValue weakref_print_exception(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "_print_exception");
    std::string text = vm.format_uncaught(args[0]);
    TValue      file = vm.sys_attr("stderr");
    if (file.is_undef()) {
        *vm.err << text;
    } else if (!file.is_none()) {
        vm.write_to(file, text);
    }
    return TValue::none();
}

TValue module_weakref_native(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("_weakref");
    Pin     pin(vm, {obj(mod)});
    Dict*   g = mod->globals;
    g->table.set(vm.str("ref"), obj(vm.b.weakref));
    g->table.set(vm.str("ReferenceType"), obj(vm.b.weakref));
    vm.def(g, "getweakrefcount", weakref_getweakrefcount);
    vm.def(g, "getweakrefs", weakref_getweakrefs);
    vm.def(g, "_print_exception", weakref_print_exception);
    return obj(mod);
}

// =============================================================================
// gc
// =============================================================================

// the objects python does not track (atomic: they reference no other object)
bool gc_atomic(TValue v) {
    if (!v.is_obj()) {
        return true;
    }
    switch (v.o->kind) {
    case ObjType::String:
    case ObjType::Bytes:
    case ObjType::ByteArray:
    case ObjType::Long:
    case ObjType::BoxedFloat:
    case ObjType::Complex:
    case ObjType::Range:
    case ObjType::Ellipsis: return v.o->subclass == nullptr;
    default: return false;
    }
}

TValue gc_collect(VM& vm, TValue, CallArgs const& args) {
    GCSafe safe(vm);
    if (args.npos > 1) {
        vm.raise(vm.b.TypeError, "collect() takes at most 1 argument (" + std::to_string(args.npos) + " given)");
    }
    if (args.npos == 1) {
        TValue gen = args[0];
        if (!gen.is_integral()) {
            vm.raise(vm.b.TypeError, "'" + vm.type_name(gen) + "' object cannot be interpreted as an integer");
        }
        if (gen.as_int() < 0 || gen.as_int() > 2) {
            vm.raise(vm.b.ValueError, "invalid generation");
        }
    }
    if (vm.nogc > 0) {
        // native code up the stack may hold values the collector does not see: later
        vm.gc_requested = true;
        return TValue::integer(0);
    }
    return TValue::integer(int64_t(vm.full_collect()));
}

TValue gc_enable(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "enable");
    vm.gc_enabled = true;
    if (vm.gc_count >= vm.gc_threshold) {
        vm.gc_requested = true;
    }
    return TValue::none();
}

TValue gc_disable(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "disable");
    vm.gc_enabled   = false;
    vm.gc_requested = false;
    return TValue::none();
}

TValue gc_isenabled(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "isenabled");
    return TValue::boolean(vm.gc_enabled);
}

TValue gc_get_count(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "get_count");
    int64_t count = int64_t(vm.gc_count) - int64_t(vm.gc_alive);
    return obj(vm.new_tuple({TValue::integer(std::max<int64_t>(count, 0)), TValue::integer(0), TValue::integer(0)}));
}

TValue gc_get_threshold(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "get_threshold");
    return obj(vm.new_tuple({TValue::integer(vm.gc_thresholds[0]), TValue::integer(vm.gc_thresholds[1]),
                             TValue::integer(vm.gc_thresholds[2])}));
}

TValue gc_set_threshold(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 3, "set_threshold");
    for (int i = 0; i < args.npos; i++) {
        if (!args[i].is_integral()) {
            vm.raise(vm.b.TypeError, "'" + vm.type_name(args[i]) + "' object cannot be interpreted as an integer");
        }
        vm.gc_thresholds[i] = args[i].as_int();
    }
    return TValue::none();
}

TValue gc_is_tracked(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "is_tracked");
    TValue v = args[0];
    if (gc_atomic(v)) {
        return TValue::boolean(false);
    }
    // python tracks a dict once it holds an object that can be in a cycle
    if (v.is<Dict>() && v.o->subclass == nullptr) {
        for (auto& e: v.as<Dict>()->table.entries) {
            if (e.alive && (!gc_atomic(e.key) || !gc_atomic(e.value))) {
                return TValue::boolean(true);
            }
        }
        return TValue::boolean(false);
    }
    return TValue::boolean(true);
}

TValue gc_is_finalized(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "is_finalized");
    return TValue::boolean(args[0].is_obj() && args[0].o->finalized);
}

// the objects `o` references directly (traverse marks them: they are unmarked again)
std::vector<GCObject*> referents(VM& vm, GCObject* o) {
    std::vector<GCObject*> gray;
    bool                   self = o->marked;
    vm.traverse(o, gray);
    for (GCObject* r: gray) {
        r->marked = false;
    }
    o->marked = self;
    return gray;
}

TValue gc_get_referents(VM& vm, TValue, CallArgs const& args) {
    std::vector<TValue> out;
    for (int i = 0; i < args.npos; i++) {
        if (args[i].is_obj() && !gc_atomic(args[i])) {
            for (GCObject* r: referents(vm, args[i].o)) {
                out.push_back(obj(r));
            }
        }
    }
    return obj(vm.new_list(std::move(out)));
}

// the internal objects of the VM are not shown (python's gc.get_objects lists python objects)
bool gc_visible(GCObject* o) {
    return o->kind != ObjType::UpVal && o->kind != ObjType::String && o->kind != ObjType::Proto;
}

TValue gc_get_referrers(VM& vm, TValue, CallArgs const& args) {
    std::vector<TValue> out;
    for (GCObject* o = vm.gc_objects; o != nullptr; o = o->gcnext) {
        if (!gc_visible(o)) {
            continue;
        }
        std::vector<GCObject*> refs = referents(vm, o);
        for (int i = 0; i < args.npos; i++) {
            if (args[i].is_obj() && std::find(refs.begin(), refs.end(), args[i].o) != refs.end()) {
                out.push_back(obj(o));
                break;
            }
        }
    }
    return obj(vm.new_list(std::move(out)));
}

TValue gc_get_objects(VM& vm, TValue, CallArgs const& args) {
    if (args.npos > 1) {
        vm.raise(vm.b.TypeError, "get_objects() takes at most 1 argument");
    }
    std::vector<TValue> out;
    for (GCObject* o = vm.gc_objects; o != nullptr; o = o->gcnext) {
        if (gc_visible(o) && !gc_atomic(obj(o))) {
            out.push_back(obj(o));
        }
    }
    return obj(vm.new_list(std::move(out)));
}

TValue gc_get_stats(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "get_stats");
    std::vector<TValue> gens;
    Pin                 pin(vm, {});
    for (int i = 0; i < 3; i++) {
        Dict* d = vm.new_dict();
        pin.add(obj(d));
        d->table.set(vm.str("collections"), TValue::integer(i == 2 ? int64_t(vm.stats.collections) : 0));
        d->table.set(vm.str("collected"), TValue::integer(i == 2 ? int64_t(vm.stats.freed) : 0));
        d->table.set(vm.str("uncollectable"), TValue::integer(0));
        gens.push_back(obj(d));
    }
    return obj(vm.new_list(std::move(gens)));
}

TValue gc_get_debug(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "get_debug");
    return TValue::integer(vm.gc_debug);
}

TValue gc_set_debug(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "set_debug");
    if (!args[0].is_integral()) {
        vm.raise(vm.b.TypeError, "'" + vm.type_name(args[0]) + "' object cannot be interpreted as an integer");
    }
    vm.gc_debug = args[0].as_int();
    return TValue::none();
}

TValue gc_noop(VM& vm, TValue, CallArgs const& args) { return TValue::none(); }
TValue gc_zero(VM& vm, TValue, CallArgs const& args) { return TValue::integer(0); }

TValue module_gc(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("gc");
    Pin     pin(vm, {obj(mod)});
    Dict*   g   = mod->globals;
    auto    def = [&](const char* name, NativeFn fn) { vm.def(g, name, fn); };
    vm.def(g, "collect", gc_collect, "generation");
    def("enable", gc_enable);
    def("disable", gc_disable);
    def("isenabled", gc_isenabled);
    def("get_count", gc_get_count);
    def("get_threshold", gc_get_threshold);
    def("set_threshold", gc_set_threshold);
    def("is_tracked", gc_is_tracked);
    def("is_finalized", gc_is_finalized);
    def("get_referents", gc_get_referents);
    def("get_referrers", gc_get_referrers);
    vm.def(g, "get_objects", gc_get_objects, "generation");
    def("get_stats", gc_get_stats);
    def("get_debug", gc_get_debug);
    def("set_debug", gc_set_debug);
    def("freeze", gc_noop);
    def("unfreeze", gc_noop);
    def("get_freeze_count", gc_zero);
    g->table.set(vm.str("garbage"), obj(vm.new_list()));
    g->table.set(vm.str("callbacks"), obj(vm.new_list()));
    for (auto const& [name, value]: std::initializer_list<std::pair<const char*, int64_t>>{
             {"DEBUG_STATS", 1}, {"DEBUG_COLLECTABLE", 2}, {"DEBUG_UNCOLLECTABLE", 4}, {"DEBUG_SAVEALL", 32},
             {"DEBUG_LEAK", 38}}) {
        g->table.set(vm.str(name), TValue::integer(value));
    }
    return obj(mod);
}

// =============================================================================
// atexit
// =============================================================================

TValue atexit_register(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1) {
        vm.raise(vm.b.TypeError, "register() takes at least 1 argument (0 given)");
    }
    TValue fn = args[0];
    bool callable = fn.is_obj() && (fn.is<Closure>() || fn.is<Native>() || fn.is<BoundMethod>() ||
                                    fn.is<Class>() || fn.is<WeakRef>() ||
                                    vm.lookup(vm.class_of(fn), vm.names.__call__) != nullptr);
    if (!callable) {
        vm.raise(vm.b.TypeError, "the first argument must be callable");
    }
    Pin   pin(vm, {});
    Tuple* pos = vm.new_tuple(std::vector<TValue>(args.pos + 1, args.pos + args.npos));
    pin.add(obj(pos));
    TValue kwargs = TValue::none();
    if (args.nkw > 0) {
        Dict* d = vm.new_dict();
        pin.add(obj(d));
        for (int i = 0; i < args.nkw; i++) {
            d->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
        }
        kwargs = obj(d);
    }
    vm.atexit_handlers->items.push_back(obj(vm.new_tuple({fn, obj(pos), kwargs})));
    return fn;
}

TValue atexit_unregister(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 1, 1, "unregister");
    GCSafe                safe(vm);
    std::vector<TValue>& items = vm.atexit_handlers->items;
    for (std::size_t i = 0; i < items.size();) {
        TValue fn = items[i].as<Tuple>()->items[0];
        if (vm.equal(fn, args[0])) {
            items.erase(items.begin() + std::ptrdiff_t(i));
        } else {
            i += 1;
        }
    }
    return TValue::none();
}

TValue atexit_run_exitfuncs(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "_run_exitfuncs");
    run_atexit(vm);
    return TValue::none();
}

TValue atexit_clear(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "_clear");
    vm.atexit_handlers->items.clear();
    return TValue::none();
}

TValue atexit_ncallbacks(VM& vm, TValue, CallArgs const& args) {
    expect_args(vm, args, 0, 0, "_ncallbacks");
    return TValue::integer(int64_t(vm.atexit_handlers->items.size()));
}

TValue module_atexit(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("atexit");
    Pin     pin(vm, {obj(mod)});
    Dict*   g = mod->globals;
    vm.def(g, "register", atexit_register, "*");
    vm.def(g, "unregister", atexit_unregister);
    vm.def(g, "_run_exitfuncs", atexit_run_exitfuncs);
    vm.def(g, "_clear", atexit_clear);
    vm.def(g, "_ncallbacks", atexit_ncallbacks);
    return obj(mod);
}

// type.__subclasses__()
TValue type_subclasses(VM& vm, TValue bound, CallArgs const& args) {
    TValue self = bound;
    int    rest = args.npos;
    if (self.is_undef()) {
        if (args.npos == 0) {
            vm.raise(vm.b.TypeError, "unbound method type.__subclasses__() needs an argument");
        }
        self = args[0];
        rest -= 1;
    }
    if (!self.is<Class>()) {
        vm.raise(vm.b.TypeError, "descriptor '__subclasses__' for 'type' objects doesn't apply to a '" +
                                     vm.type_name(self) + "' object");
    }
    if (rest != 0) {
        vm.raise(vm.b.TypeError, "type.__subclasses__() takes no arguments (" + std::to_string(rest) + " given)");
    }
    std::vector<TValue> subs;
    for (Class* sub: self.as<Class>()->subclasses) {
        subs.push_back(obj(sub));
    }
    return obj(vm.new_list(std::move(subs)));
}

}  // namespace

void VM::init_weakref() {
    Class* cls      = new_class("ReferenceType", {});
    cls->ctor       = ctor_weakref;
    cls->is_builtin = true;
    cls->dict.set(str("__module__"), str("weakref"));
    b.weakref = cls;
    def(cls, "__init__", weakref_init, "*");
    def(cls, "__call__", weakref_call, "*");
    def(cls, "__hash__", weakref_hash);
    def(cls, "__eq__", weakref_eq<true>);
    def(cls, "__ne__", weakref_eq<false>);
    def(cls, "__repr__", weakref_repr);
    {
        Native* native = new_native("__callback__", weakref_callback);
        native->owner  = cls->name;
        Property* prop = alloc<Property>();
        prop->fget     = obj(native);
        prop->fset     = TValue::none();
        prop->fdel     = TValue::none();
        cls->dict.set(str("__callback__"), obj(prop));
    }

    atexit_handlers = alloc_permanent<List>();

    def(b.type, "__subclasses__", type_subclasses);
    // the native modules of the VM core: rvm/library.cpp lists their names (is_native_module /
    // provides_module), checked against them by tests/rvm_library_test.cpp
    def("__native_module__weakref", module_weakref_native);
    def("__native_module_gc", module_gc);
    def("__native_module_atexit", module_atexit);
}

}  // namespace rvm
}  // namespace lython
