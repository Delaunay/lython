//
// threads: VMs running on other threads, channels, shared memory and atomics
//
// There is no global interpreter lock and no shared object heap: every thread runs its own VM
// (heap, collector, event loop). The threads exchange values by copy (portable.h) and can share
// raw memory (shared_buffer) on which they use atomic operations; the higher level shared
// structures (locks, queues over shared memory...) are built by the programs on these.
//
//  Thread(target, args=(), kwargs=None, *, name=None, source=None)
//      start()              runs target(*args, **kwargs) in a new VM on a new OS thread (needs
//                           the Threads capability: PermissionError otherwise), returns the thread
//      join(timeout=None)   waits for the end of the thread and returns a copy of the result of
//                           target, or raises a copy of its exception (TimeoutError when the
//                           timeout expires first)
//      is_alive(), ident, name, traceback (the text of the uncaught exception of the thread)
//      await join_async()   join() in an asyncio task: the event loop runs the other tasks
//                           while the thread runs (the end of the thread posts to the inbox of
//                           the loop, loop.h)
//  spawn(target, *args, **kwargs)   Thread(target, args, kwargs).start()
//
//      The target crosses to the new VM by name: a function (or class) defined at the top level
//      of a module (or in a class), which the new VM imports. The main module (`__main__`) is
//      imported again in the new VM from its source under the name `__mp_main__` (its code
//      guarded by `if __name__ == "__main__":` does not run again, like python's
//      multiprocessing), or `source` is the code of that module (target is then the name of
//      one of its functions). "module:qualname" names a function of an importable module.
//      The arguments and the result are copied (portable.h: None, bool, int, float, complex,
//      str, bytes, bytearray, tuple, list, dict, set, frozenset, nested; shared memoryviews,
//      channels and threads are shared). The new VM has the capabilities, sys.path, sys.argv
//      and module loaders of its parent. Without the Output capability what it prints is
//      captured and written to the output of the VM joining it.
//      A VM joins the threads it started when it is destroyed (the end of the program waits).
//
//  Channel(maxsize=0)   a queue of copied values between VMs (maxsize 0: unbounded)
//      send(value, timeout=None), recv(timeout=None)   TimeoutError when the timeout expires,
//                           ChannelClosed when the channel is closed (recv returns the values
//                           sent before close() first)
//      close(), closed, maxsize, len(ch), iteration (recv until closed)
//      await recv_async(), await send_async(value): recv / send in an asyncio task, without
//                           blocking the event loop: the task waits for the channel to be ready
//                           (another thread, or another task of the same loop, sends / receives /
//                           closes it: the channel posts to the inbox of the loop, loop.h). A
//                           timeout is asyncio's: asyncio.wait_for(ch.recv_async(), 1). The
//                           blocking recv / send of a task block the whole loop.
//      _try_recv(), _try_send(v), _watch(id, writing), _unwatch(id): what recv_async /
//                           send_async are made of (asyncio._channel_recv / _channel_send)
//
//  shared_buffer(size)      a memoryview (format 'B') of new zeroed shared memory: sent to
//                           another VM it views the same memory (cast it: view.cast('q'))
//  is_shared(view)
//
//  atomic_load(view, i), atomic_store(view, i, v), atomic_exchange(view, i, v),
//  atomic_compare_exchange(view, i, expected, desired), atomic_add / atomic_sub / atomic_and /
//  atomic_or / atomic_xor(view, i, v): sequentially consistent operations on the integer item
//  `i` of a one dimensional memoryview of format b B h H i I l L q Q n N (aligned). They return
//  the previous value (store returns the value stored); the values wrap modulo 2**bits.
//  atomic_wait(view, i, expected, timeout=None): blocks while the item is `expected`, until an
//  atomic_notify of it: "ok", "not-equal" (it was not `expected`) or "timed-out"
//  atomic_notify(view, i, count=None): wakes `count` (all) waiters of the item, returns how many
//  atomic_fence()
//
//  get_ident(), cpu_count(), available (False when the build has no threads: WebAssembly
//  without pthreads, where start() is a RuntimeError)
//

#include "rvm/loop.h"
#include "rvm/object.h"
#include "rvm/portable.h"
#include "rvm/vm.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <thread>

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
#    define LY_THREADS 0
#else
#    define LY_THREADS 1
#endif

namespace lython {
namespace rvm {

namespace {

constexpr bool has_threads = LY_THREADS != 0;

TValue obj(GCObject* o) { return TValue::object(o); }

// =============================================================================
// Arguments
// =============================================================================

// the receiver and the arguments of a method (bound or called on the class)
struct Method {
    Method(VM& vm, TValue bound, CallArgs const& args, const char* name): args(args), name(name) {
        if (bound.is_undef()) {
            if (args.npos == 0) {
                vm.raise(vm.b.TypeError, std::string(name) + "() needs an argument");
            }
            self  = args.pos[0];
            first = 1;
        } else {
            self = bound;
        }
    }

    int    size() const { return args.npos - first; }
    // the argument `index` (positional) or the keyword `kw`, undef when absent
    TValue get(int index, const char* kw = nullptr) const {
        if (index < size()) {
            return args.pos[first + index];
        }
        if (kw != nullptr) {
            if (TValue const* v = args.keyword(kw)) {
                return *v;
            }
        }
        return TValue::undef();
    }
    void count(VM& vm, int min, int max) const {
        if (size() < min || size() > max) {
            vm.raise(vm.b.TypeError, std::string(name) + "() takes from " + std::to_string(min) + " to " +
                                         std::to_string(max) + " positional arguments but " +
                                         std::to_string(size()) + " were given");
        }
    }

    CallArgs const& args;
    const char*     name;
    TValue          self;
    int             first = 0;
};

// the argument `index` of a function or its keyword `kw`
TValue arg(CallArgs const& args, int index, const char* kw = nullptr) {
    if (index < args.npos) {
        return args.pos[index];
    }
    if (kw != nullptr) {
        if (TValue const* v = args.keyword(kw)) {
            return *v;
        }
    }
    return TValue::undef();
}

void count_args(VM& vm, CallArgs const& args, const char* name, int min, int max) {
    if (args.npos < min || args.npos > max) {
        vm.raise(vm.b.TypeError, std::string(name) + "() takes from " + std::to_string(min) + " to " +
                                     std::to_string(max) + " positional arguments but " +
                                     std::to_string(args.npos) + " were given");
    }
}

int64_t int_arg(VM& vm, TValue v, const char* what) {
    v = vm.plain(v);
    if (!v.is_integral()) {
        vm.raise(vm.b.TypeError, std::string(what) + " must be an int, not '" + vm.type_name(v) + "'");
    }
    return v.as_int();
}

// a timeout argument: < 0 is None (wait forever)
double timeout_arg(VM& vm, TValue v) {
    if (v.is_undef() || v.is_none()) {
        return -1;
    }
    v = vm.plain(v);
    if (!v.is_number()) {
        vm.raise(vm.b.TypeError, "timeout must be a number or None, not '" + vm.type_name(v) + "'");
    }
    double t = v.as_float();
    if (std::isnan(t) || t < 0) {
        vm.raise(vm.b.ValueError, "timeout must be a non-negative number");
    }
    return t;
}

Class* builtin_class(VM& vm, const char* name) {
    TValue* cls = vm.builtins->table.find(vm.str(name));
    return cls != nullptr && cls->is<Class>() ? cls->as<Class>() : vm.b.RuntimeError;
}

[[noreturn]] void raise_timeout(VM& vm, std::string const& message) {
    vm.raise(builtin_class(vm, "TimeoutError"), message);
}

// the class `name` of the threads module of vm
Class* module_class(VM& vm, const char* name) {
    TValue mod = vm.import("threads", nullptr);
    if (mod.is<Module>()) {
        TValue* cls = mod.as<Module>()->globals->table.find(vm.str(name));
        if (cls != nullptr && cls->is<Class>()) {
            return cls->as<Class>();
        }
    }
    vm.raise(vm.b.RuntimeError, std::string("threads.") + name + " is missing");
}

TValue new_handle(VM& vm, const char* cls, std::shared_ptr<NativeState> state) {
    Class*    c    = module_class(vm, cls);
    Instance* inst = vm.alloc<Instance>();
    inst->cls      = c;
    inst->native   = std::move(state);
    return obj(inst);
}

template <typename T>
std::shared_ptr<T> state_of(VM& vm, TValue self, const char* cls, const char* method) {
    if (self.is<Instance>()) {
        if (auto state = std::dynamic_pointer_cast<T>(self.as<Instance>()->native)) {
            return state;
        }
    }
    vm.raise(vm.b.TypeError, std::string("descriptor '") + method + "' requires a 'threads." + cls +
                                 "' object but received '" + vm.type_name(self) + "'");
}

// the VM a thread of this thread runs (its limits, its deadline): a thread started by a thread
// runs under the limits of the VM that started it too
thread_local VM* running_vm = nullptr;

// the deadline of the waits of the VM running on this thread (VM::wait_deadline): the epoch when
// this thread runs no VM, or its VM has no wall time limit
std::chrono::steady_clock::time_point thread_deadline() {
    VM* vm = running_vm;
    return vm != nullptr ? vm->wait_deadline() : std::chrono::steady_clock::time_point{};
}

// waits on `cv` until `ready` (timeout < 0: forever), false when the timeout expired. The wait
// ends at the deadline of the run of `vm` too (VM::wait_deadline): a blocking wait of a sandbox
// never outlives the wall time of its run (VM::time_limit)
//
// A wait without a timeout is unbounded when the run has no wall time limit, as master's and
// CPython's are: a program that joins a thread that sleeps for a long time blocks until the
// thread is done. A run with a wall time limit waits until its deadline and ends with
// StopReason::Time (VM::check_wait)
template <typename Pred>
bool wait_until(VM& vm, std::condition_variable& cv, std::unique_lock<std::mutex>& lock, double timeout,
                Pred ready, const char* what) {
    if (ready()) {
        return true;
    }
    if (!has_threads) {
        // nothing else can make it ready
        if (timeout < 0) {
            vm.raise(vm.b.RuntimeError,
                     std::string(what) + " would block forever: threads are not available in this build");
        }
        return false;
    }
    std::chrono::steady_clock::time_point deadline = vm.wait_deadline();
    if (timeout < 0) {
        // a wait without a timeout is unbounded when the run has no wall time limit (the
        // deadline above is the epoch): a program that joins a thread that sleeps for a long time
        // blocks until the thread is done, as CPython's does. A run with a wall time limit waits
        // until its deadline (VM::wait_deadline) and ends with StopReason::Time
        if (deadline.time_since_epoch().count() == 0) {
            cv.wait(lock, ready);
            return true;
        }
        timeout = std::chrono::duration<double>(deadline - std::chrono::steady_clock::now()).count();
    }
    if (timeout <= 0) {
        // the wait of this run is over: it ends here
        vm.check_wait(deadline);
        return false;
    }
    bool done = cv.wait_for(lock, std::chrono::duration<double>(timeout), ready);
    if (!done) {
        vm.check_wait(deadline);
    }
    return done;
}

// the same wait on the VM of this thread (a native that has no VM of its own: the channel of a
// thread, the bootstrap of a thread): the deadline of the run of that VM ends the wait too
bool wait_until_thread(VM& vm, std::condition_variable& cv, std::unique_lock<std::mutex>& lock,
                       double timeout, std::function<bool()> ready, const char* what) {
    if (ready()) {
        return true;
    }
    if (!has_threads) {
        if (timeout < 0) {
            vm.raise(vm.b.RuntimeError,
                     std::string(what) + " would block forever: threads are not available in this build");
        }
        return false;
    }
    std::chrono::steady_clock::time_point deadline = thread_deadline();
    if (timeout < 0) {
        // never unbounded: the bound of the VM of this thread (VM::wait_bound), read against the
        // steps the thread has left of the budget of the run that started it. A channel that is
        // empty for ever must not hang the program that reads it
        timeout = deadline.time_since_epoch().count() != 0
                      ? std::chrono::duration<double>(deadline - std::chrono::steady_clock::now()).count()
                      : vm.wait_bound(vm.steps_left_count());
    }
    if (timeout <= 0) {
        vm.check_wait(deadline);
        return false;
    }
    bool done = cv.wait_for(lock, std::chrono::duration<double>(timeout), ready);
    if (!done) {
        vm.check_wait(deadline);
    }
    return done;
}

// =============================================================================
// Thread identity
// =============================================================================

std::atomic<uint64_t> next_ident{1};

uint64_t& current_ident() {
    thread_local uint64_t ident = 0;
    if (ident == 0) {
        ident = next_ident.fetch_add(1);
    }
    return ident;
}

// =============================================================================
// Watchers: the asyncio tasks waiting on a channel or a thread (loop.h, LoopInbox)
// =============================================================================

// Used under the mutex of the object watched: a watch is the inbox of the loop of the waiting VM
// and the id its python loop maps to a future. Every watch is posted (then forgotten) when the
// object may be ready: the tasks try again and watch again when another task was first
struct Watchers {
    struct Watch {
        std::shared_ptr<LoopInbox> inbox;
        int64_t                    id;
    };
    std::vector<Watch> watches;

    void add(std::shared_ptr<LoopInbox> inbox, int64_t id) { watches.push_back({std::move(inbox), id}); }

    void remove(LoopInbox const* inbox, int64_t id) {
        for (std::size_t i = 0; i < watches.size(); i++) {
            if (watches[i].inbox.get() == inbox && watches[i].id == id) {
                watches.erase(watches.begin() + std::ptrdiff_t(i));
                return;
            }
        }
    }

    void post_all() {
        for (Watch& w: watches) {
            w.inbox->post(w.id);
        }
        watches.clear();
    }
};

// the inbox of the loop of vm (the python loop of asyncio is running: _loop is imported)
std::shared_ptr<LoopInbox> inbox_of(VM& vm) { return loop_of(vm).inbox(); }

// the id of a watch
int64_t watch_id(VM& vm, Method const& m) { return int_arg(vm, m.get(0, "id"), "id"); }

// the coroutine asyncio.<helper>(*args): the awaitable methods are written in python
TValue asyncio_helper(VM& vm, const char* helper, std::initializer_list<TValue> args) {
    TValue mod = vm.import_library("asyncio", "the awaitables of threads");
    if (!mod.is<Module>()) {
        vm.raise(vm.b.ImportError, "cannot import asyncio");
    }
    TValue* fn = mod.as<Module>()->globals->table.find(vm.str(helper));
    if (fn == nullptr) {
        vm.raise(vm.b.AttributeError, std::string("module 'asyncio' has no attribute '") + helper + "'");
    }
    return vm.call(*fn, args);
}

// =============================================================================
// Channel
// =============================================================================

struct ChannelState: NativeState {
    std::mutex              mutex;
    std::condition_variable readable;
    std::condition_variable writable;
    std::deque<Portable>    items;
    std::size_t             maxsize = 0;
    bool                    closed  = false;
    Watchers                readers;  // asyncio tasks waiting for an item (or close)
    Watchers                writers;  // asyncio tasks waiting for room (or close)

    bool can_recv() const { return closed || !items.empty(); }
    bool can_send() const { return closed || maxsize == 0 || items.size() < maxsize; }

    TValue wrap(VM& vm, std::shared_ptr<NativeState> const& self) override {
        return new_handle(vm, "Channel", self);
    }
};

[[noreturn]] void raise_closed(VM& vm, std::string const& message) {
    vm.raise(module_class(vm, "ChannelClosed"), message);
}

TValue channel_ctor(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "Channel", 0, 1);
    TValue  size    = arg(args, 0, "maxsize");
    int64_t maxsize = size.is_undef() || size.is_none() ? 0 : int_arg(vm, size, "maxsize");
    if (maxsize < 0) {
        vm.raise(vm.b.ValueError, "maxsize must be >= 0");
    }
    auto state     = std::make_shared<ChannelState>();
    state->maxsize = std::size_t(maxsize);
    return new_handle(vm, "Channel", state);
}

TValue channel_send(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "send");
    m.count(vm, 1, 2);
    auto   ch      = state_of<ChannelState>(vm, m.self, "Channel", "send");
    double timeout = timeout_arg(vm, m.get(1, "timeout"));
    // copied before the lock: the copy may raise
    Portable value = to_portable(vm, m.get(0));

    std::unique_lock<std::mutex> lock(ch->mutex);
    bool ok = wait_until(
        vm, ch->writable, lock, timeout, [&]() { return ch->can_send(); }, "send on a full channel");
    if (ch->closed) {
        lock.unlock();
        raise_closed(vm, "send on a closed channel");
    }
    if (!ok) {
        lock.unlock();
        raise_timeout(vm, "send timed out: the channel is full");
    }
    ch->items.push_back(std::move(value));
    ch->readers.post_all();
    lock.unlock();
    ch->readable.notify_one();
    return TValue::none();
}

// recv: false when the channel is closed and empty (out not set)
bool channel_take(VM& vm, ChannelState& ch, double timeout, Portable& out) {
    std::unique_lock<std::mutex> lock(ch.mutex);
    // the VM of this thread (a thread of a thread: running_vm) ends the wait at its deadline too
    bool ok = wait_until_thread(
        vm, ch.readable, lock, timeout, [&]() { return ch.can_recv(); }, "recv on an empty channel");
    if (!ok) {
        lock.unlock();
        raise_timeout(vm, "recv timed out: the channel is empty");
    }
    if (ch.items.empty()) {
        return false;
    }
    out = std::move(ch.items.front());
    ch.items.pop_front();
    ch.writers.post_all();
    lock.unlock();
    ch.writable.notify_one();
    return true;
}

TValue channel_recv(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "recv");
    m.count(vm, 0, 1);
    auto     ch      = state_of<ChannelState>(vm, m.self, "Channel", "recv");
    double   timeout = timeout_arg(vm, m.get(0, "timeout"));
    Portable value;
    if (!channel_take(vm, *ch, timeout, value)) {
        raise_closed(vm, "recv on a closed channel");
    }
    return from_portable(vm, value);
}

TValue channel_next(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "__next__");
    m.count(vm, 0, 0);
    auto     ch = state_of<ChannelState>(vm, m.self, "Channel", "__next__");
    Portable value;
    if (!channel_take(vm, *ch, -1, value)) {
        vm.raise_value(vm.make_exception(vm.b.StopIteration, ""));
    }
    return from_portable(vm, value);
}

TValue channel_iter(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "__iter__");
    m.count(vm, 0, 0);
    state_of<ChannelState>(vm, m.self, "Channel", "__iter__");
    return m.self;
}

TValue channel_close(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "close");
    m.count(vm, 0, 0);
    auto ch = state_of<ChannelState>(vm, m.self, "Channel", "close");
    {
        std::lock_guard<std::mutex> lock(ch->mutex);
        ch->closed = true;
        ch->readers.post_all();
        ch->writers.post_all();
    }
    ch->readable.notify_all();
    ch->writable.notify_all();
    return TValue::none();
}

// _try_recv(): (True, value), or (False, None) when the channel is empty; ChannelClosed when it
// is closed and empty
TValue channel_try_recv(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_try_recv");
    m.count(vm, 0, 0);
    auto     ch = state_of<ChannelState>(vm, m.self, "Channel", "_try_recv");
    Portable value;
    {
        std::unique_lock<std::mutex> lock(ch->mutex);
        if (ch->items.empty()) {
            bool closed = ch->closed;
            lock.unlock();
            if (closed) {
                raise_closed(vm, "recv on a closed channel");
            }
            return obj(vm.new_tuple({TValue::boolean(false), TValue::none()}));
        }
        value = std::move(ch->items.front());
        ch->items.pop_front();
        ch->writers.post_all();
    }
    ch->writable.notify_one();
    Pin    pin(vm, {});
    TValue v = from_portable(vm, value);
    pin.add(v);
    return obj(vm.new_tuple({TValue::boolean(true), v}));
}

// _try_send(value): True when sent, False when the channel is full; ChannelClosed when closed
TValue channel_try_send(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_try_send");
    m.count(vm, 1, 1);
    auto     ch    = state_of<ChannelState>(vm, m.self, "Channel", "_try_send");
    Portable value = to_portable(vm, m.get(0));
    {
        std::unique_lock<std::mutex> lock(ch->mutex);
        if (ch->closed) {
            lock.unlock();
            raise_closed(vm, "send on a closed channel");
        }
        if (!ch->can_send()) {
            return TValue::boolean(false);
        }
        ch->items.push_back(std::move(value));
        ch->readers.post_all();
    }
    ch->readable.notify_one();
    return TValue::boolean(true);
}

// _watch(id, writing=False): posts `id` to the loop of this VM when the channel may be ready to
// recv (send when writing); False (nothing watched) when it is ready now
TValue channel_watch(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_watch");
    m.count(vm, 1, 2);
    auto    ch      = state_of<ChannelState>(vm, m.self, "Channel", "_watch");
    int64_t id      = watch_id(vm, m);
    TValue  w       = m.get(1, "writing");
    bool    writing = !w.is_undef() && vm.truthy(w);
    auto    inbox   = inbox_of(vm);

    std::lock_guard<std::mutex> lock(ch->mutex);
    if (writing ? ch->can_send() : ch->can_recv()) {
        return TValue::boolean(false);
    }
    (writing ? ch->writers : ch->readers).add(std::move(inbox), id);
    return TValue::boolean(true);
}

TValue channel_unwatch(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_unwatch");
    m.count(vm, 1, 1);
    auto    ch    = state_of<ChannelState>(vm, m.self, "Channel", "_unwatch");
    int64_t id    = watch_id(vm, m);
    auto    inbox = inbox_of(vm);

    std::lock_guard<std::mutex> lock(ch->mutex);
    ch->readers.remove(inbox.get(), id);
    ch->writers.remove(inbox.get(), id);
    return TValue::none();
}

TValue channel_recv_async(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "recv_async");
    m.count(vm, 0, 0);
    state_of<ChannelState>(vm, m.self, "Channel", "recv_async");
    return asyncio_helper(vm, "_channel_recv", {m.self});
}

TValue channel_send_async(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "send_async");
    m.count(vm, 1, 1);
    state_of<ChannelState>(vm, m.self, "Channel", "send_async");
    return asyncio_helper(vm, "_channel_send", {m.self, m.get(0)});
}

TValue channel_closed(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "closed");
    auto                        ch = state_of<ChannelState>(vm, m.self, "Channel", "closed");
    std::lock_guard<std::mutex> lock(ch->mutex);
    return TValue::boolean(ch->closed);
}

TValue channel_maxsize(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "maxsize");
    auto   ch = state_of<ChannelState>(vm, m.self, "Channel", "maxsize");
    return TValue::integer(int64_t(ch->maxsize));
}

TValue channel_len(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "__len__");
    auto                        ch = state_of<ChannelState>(vm, m.self, "Channel", "__len__");
    std::lock_guard<std::mutex> lock(ch->mutex);
    return TValue::integer(int64_t(ch->items.size()));
}

TValue channel_repr(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "__repr__");
    auto                        ch = state_of<ChannelState>(vm, m.self, "Channel", "__repr__");
    std::lock_guard<std::mutex> lock(ch->mutex);
    return vm.str("<threads.Channel len=" + std::to_string(ch->items.size()) +
                  " maxsize=" + std::to_string(ch->maxsize) + (ch->closed ? " closed>" : ">"));
}

// =============================================================================
// Thread
// =============================================================================

// the module `__mp_main__` of a thread: the source of the main module of its parent
struct MainLoader: Loader {
    MainLoader(std::string code, std::string file): code(std::move(code)), file(std::move(file)) {}

    bool find(std::string const& name, std::vector<std::string> const&, ModuleSource& out) override {
        if (name != "__mp_main__") {
            return false;
        }
        out.code = code;
        out.file = file;
        return true;
    }
    bool read_source(std::string const& f, std::string& out) override {
        if (f != file) {
            return false;
        }
        out = code;
        return true;
    }

    std::string code;
    std::string file;
};

// what the new VM runs
struct ThreadJob {
    // the target: module ("builtins", "__mp_main__", ...) and qualified name
    std::string module;
    std::string qualname;
    Portable    args;    // tuple
    Portable    kwargs;  // dict
    // the main module of the parent (imported as __mp_main__), file: `<none>` when it has none
    std::string main_source;
    std::string main_file;
    // the configuration of the parent
    Capabilities                         caps;
    std::vector<std::shared_ptr<Loader>> loaders;
    std::vector<std::string>             path;
    std::vector<std::string>             argv;
    std::string                          loop_backend;
    std::size_t                          gc_stress = 0;
    // the depth the VM of the thread may reach (VM::max_depth): copied back into the VM of the
    // thread (thread_main), so a thread cannot outlive the depth of the program that started it
    int                                  max_depth = 1000;
    // the limits of the VM that started the thread: a thread cannot outlive its budget
    bool     step_limited   = false;
    int64_t  step_budget    = 0;
    // the budget of the sandbox the run was made with (VM::step_budget_total): the thread spends
    // it, whatever the steps its VM spent of it (0: a VM whose steps were set by hand)
    int64_t  step_budget_total = 0;
    // the steps of the run the thread was started by (VM::steps_left): the thread spends them
    // with its parent, so neither of them gets a budget of its own. Null when the parent VM had
    // no step budget (a VM whose steps were set by hand, the VM of the constant folding)
    std::shared_ptr<std::atomic<int64_t>> steps_left;
    double   time_limit     = 0;
    std::size_t memory_cap     = 0;
    std::size_t max_output     = 0;
    std::size_t max_object_size = 0;
    // the optimize level of the parent (VM::optimize): the thread compiles its own code, so it
    // must strip the asserts and fold `__debug__` the same way the parent does
    int                                  optimize = 0;
    // the coverage of the parent (rvm/coverage.h): the thread records into it too, so the report
    // of the run holds the lines the thread ran. The thread has its own prototypes (its own VM):
    // they are snapshotted into the shared record before its VM is gone (FileCoverage::snapshot)
    std::shared_ptr<Coverage> coverage;
};

struct ThreadState: NativeState {
    // the joiner of this thread (start_thread): declared here, defined below, so that the state
    // can hold it
    struct Joiner;
    enum class Status
    {
        New,
        Running,
        Done
    };

    std::string name;
    ThreadJob   job;

    std::mutex              mutex;
    std::condition_variable finished;
    Status                  status = Status::New;
    uint64_t                ident  = 0;
    bool                    ok     = false;
    Portable                result;
    PortableException       error;
    // the VM of the thread runs the program of its job (thread_main): the job holds it for the
    // duration of the thread, so the end of the program can stop the thread that is still running
    // (stop_running_threads). Set while the VM of the thread runs, cleared when it is over
    std::shared_ptr<VM> vm;
    // a limit of the run stopped the thread (LimitError in thread_main): the join of a program
    // that joins it rethrows it, so the run reports the reason of the limit and not a python
    // RuntimeError the guest could catch
    bool              limited      = false;
    rvm::StopReason   limit_reason = rvm::StopReason::Finished;
    std::string       limit_error;
    // what a VM without the Output capability printed (written by the first join)
    std::string captured_out;
    std::string captured_err;
    bool        output_written = false;
    Watchers    joiners;  // asyncio tasks waiting for the end of the thread

    std::mutex  join_mutex;
    std::thread thread;
    // the joiner of this thread (start_thread): the thread holds it, so the state it points at
    // stays alive until the OS thread is over, whatever the program did with the joiner. A weak
    // reference: the joiner holds the state, so a strong one here would be a cycle of two
    // shared_ptrs the process never breaks (it is released when the thread is joined, below)
    std::weak_ptr<Joiner> joiner;

    // joins the OS thread (once, after it finished). The joiner is taken first: joining releases
    // the last reference of the program to this state, and the joiner holds the last one of the
    // thread object itself
    void join_native() {
        std::shared_ptr<Joiner> held = joiner.lock();
        std::lock_guard<std::mutex>   lock(join_mutex);
        if (thread.joinable() && thread.get_id() != std::this_thread::get_id()) {
            thread.join();
        }
        // the OS thread is over: the joiner is not needed any more, and the state is released here
        joiner.reset();
    }

    // joins the OS thread, but not for longer than `seconds`: a thread of a program that loops
    // for ever must not hang the end of that program (VM::~VM waits for the threads it started).
    // The OS thread is detached then and dies with the process; a thread that loops for ever
    // spends the budget it shares with its program, so the bound is read against the steps it has
    // left of that budget (join_pending_threads)
    void join_bounded(double seconds) {
        {
            std::shared_ptr<Joiner> held = joiner.lock();
            std::unique_lock<std::mutex> lock(join_mutex);
            if (!thread.joinable() || thread.get_id() == std::this_thread::get_id()) {
                return;
            }
            if (finished.wait_for(lock, std::chrono::duration<double>(seconds),
                                  [&]() { return status == ThreadState::Status::Done; })) {
                thread.join();
            } else {
                // the thread is still running: the end of the program does not wait for it, and
                // it does not run the VM of a program that is over either (stop_running_threads
                // stops it). The OS thread is left to finish on its own
                thread.detach();
            }
        }
        // the joiner is not needed any more, and the state is released here
        joiner.reset();
    }

    TValue wrap(VM& vm, std::shared_ptr<NativeState> const& self) override {
        return new_handle(vm, "Thread", self);
    }
};

// held by the thread that started a thread: the thread is joined when that thread is over, by
// join_pending_threads (the end of the program waits for the threads it started). The join is not
// held by the VM of the thread that started it: a thread of it may be joining one of them while
// the VM is destroyed, and the two would then wait for each other
struct ThreadState::Joiner {
    explicit Joiner(std::shared_ptr<ThreadState> state): state(std::move(state)) {}
    ~Joiner() = default;

    Joiner(Joiner const&)            = delete;
    Joiner& operator=(Joiner const&) = delete;

    std::shared_ptr<ThreadState> state;
};

// the job of the thread running on this OS thread (set while its VM runs the bootstrap)
thread_local ThreadState* running_job = nullptr;

// the threads this thread started and has not joined yet (ThreadState::Joiner). The list is per thread
// and not held by the VM: the VM of a thread is destroyed while a thread of it may be joining one
// of them (VM::~VM), and a thread that never finishes would then hang the program for ever
std::vector<std::shared_ptr<ThreadState::Joiner>>& pending_joiners() {
    thread_local std::vector<std::shared_ptr<ThreadState::Joiner>> joiners;
    return joiners;
}

// the bound of a join that never ends (ThreadState::join_bounded): a thread of a program that
// loops for ever must not hang the end of that program
static constexpr double joiner_seconds = 30;

// joins the threads of `pending_joiners` this thread started (VM::~VM: the end of the program
// waits for them). The list is taken first: a thread joined here starts a thread of its own while
// it is joined, and that one is joined by the next pass of this loop
//
// `lython::rvm::join_thread` is the name VM::~VM calls: the threads of a program are joined by
// the thread that started them, not by the VM of that thread (a thread of it may be joining one
// of them while the VM is destroyed)
void join_pending_threads() {
    std::vector<std::shared_ptr<ThreadState::Joiner>> joiners;
    joiners.swap(pending_joiners());
    for (std::size_t i = 0;; i++) {
        if (i >= joiners.size()) {
            if (pending_joiners().empty()) {
                return;
            }
            joiners.clear();
            joiners.swap(pending_joiners());
            i = 0;
            continue;
        }
        // the thread is joined with a bound: a thread of a program that loops for ever must not
        // hang the end of that program (the OS thread is detached then and dies with the process).
        // A thread that loops for ever spends the budget it shares with its program (VM::step), so
        // the bound is read against the steps it has left of that budget, and against the wall
        // time of the run when the program has one
        int64_t steps = 0;
        {
            std::lock_guard<std::mutex> lock(joiners[i]->state->mutex);
            steps = joiners[i]->state->job.steps_left != nullptr
                        ? joiners[i]->state->job.steps_left->load(std::memory_order_relaxed)
                        : 0;
        }
        // the bound of the thread: the wall time of the run when it has one, else the steps the
        // thread has left of the budget it shares with the program that started it read as seconds
        // (a thread that spends its whole budget is over in a fraction of a second), else the
        // bound of a VM with no limit. The bound is a bound: a thread that never finishes is left
        // to the OS thread it runs on, and the VM of that thread is stopped (stop_running_threads)
        double bound = joiners[i]->state->job.time_limit != 0
                           ? joiners[i]->state->job.time_limit
                           : std::max<double>(static_cast<double>(steps) / 100000.0,
                                               joiner_seconds / 100.0);
        joiners[i]->state->join_bounded(bound);
        // the joiner of this thread is released here: it is the last reference of the list to it,
        // and the state holds a weak one (ThreadState::joiner), so the cycle is broken
        joiners[i].reset();
    }
}

void thread_main(std::shared_ptr<ThreadState> state) {
    current_ident() = state->ident;
    ThreadJob& job  = state->job;
    {
        VM vm(job.caps);
        vm.loaders = job.loaders;
        if (!job.main_source.empty()) {
            vm.loaders.insert(vm.loaders.begin(), std::make_shared<MainLoader>(job.main_source, job.main_file));
        }
        vm.path         = job.path;
        vm.argv         = job.argv;
        // without the host of the parent (rvm/loop.h): its "host" backend is the default one
        vm.loop_backend = job.loop_backend == "host" ? "" : job.loop_backend;
        vm.max_depth    = job.max_depth;
        // the limits of the VM that started it: a thread cannot outlive its budget
        vm.step_limited     = job.step_limited;
        // the budget of the run this thread is started by (the budget of the sandbox, whatever
        // the steps its VM spent of it): the thread spends the budget of the run
        vm.step_budget       = job.step_budget_total != 0 ? job.step_budget_total : job.step_budget;
        vm.step_budget_total = job.step_budget_total;
        // the steps of the run this thread was started by: the same counter as the parent's, so
        // the two spend one budget and the thread cannot outlive it
        vm.steps_left = job.steps_left;
        // the cache is read at the first safe point of the thread (VM::step -> VM::sync_steps),
        // not here: the counter is spent by the parent while the thread is started
        vm.steps_cache = 0;
        vm.time_limit       = job.time_limit;
        vm.memory_cap       = job.memory_cap;
        vm.max_output       = job.max_output;
        vm.max_object_size  = job.max_object_size;
        // the asserts of the thread are stripped like the ones of the parent (ANormalForm::optimize)
        vm.set_optimize(job.optimize);
        vm.coverage     = job.coverage;
        vm.main_source  = job.main_source;
        // not the bootstrap below: a thread of this thread finds the same main module
        vm.main_file    = job.main_file.empty() ? "<none>" : job.main_file;
        if (job.gc_stress > 0) {
            vm.set_gc_stress(job.gc_stress);
        }

        running_job      = state.get();
        running_vm       = &vm;
        // the VM of the thread is reachable from the state: the end of the program stops the
        // threads that are still running (stop_running_threads)
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->vm = std::shared_ptr<VM>(&vm, [](VM*) {});
            }
        // the bootstrap below is the program of the thread: it runs under the limits of the run
        // it belongs to (VM::run_source spends the steps of the run from the budget of the
        // sandbox, and the counter the threads of the program share is the one of that run). It
        // is not the main module of the program that started it (VM::run_source keeps the main
        // module of that program, the source the threads run as __mp_main__)
        RunResult result = vm.run_source("import threads\nthreads._run_thread()\n", "<thread>");
        running_job      = nullptr;
        running_vm       = nullptr;

        // the coverage of the thread (rvm/coverage.h): the VM of the thread is gone at the end of
        // this function, so its prototypes are snapshotted into the coverage of the parent here.
        // The thread ran the main module as `__mp_main__`, under the file name of the parent (or
        // `<thread source>` for a source= thread), so the snapshot merges into the record of that
        // file: the two recordings are of the same lines and FileCoverage::snapshot merges them
        // by line and by branch
        if (vm.coverage != nullptr && !job.main_file.empty()) {
            vm.snapshot_coverage(job.main_file, result.protos);
        }

        {
            std::lock_guard<std::mutex> lock(state->mutex);
            // a limit of the run stopped the thread: the join of the program that joins it throws
            // the same LimitError (thread_join), so the run reports the reason of the limit and
            // not a python RuntimeError the guest could catch
            if (!result.ok && result.reason != rvm::StopReason::Finished) {
                state->limited     = true;
                state->limit_reason = result.reason;
                state->limit_error  = result.error;
            }
            // the bootstrap failed (it catches the errors of the target)
            if (!result.ok && !state->ok && state->error.qualname.empty()) {
                state->error.module    = "builtins";
                state->error.qualname  = "RuntimeError";
                state->error.message   = "the thread failed: " + result.error;
                state->error.traceback = result.error;
                state->error.args      = Portable(Portable::Kind::Tuple,
                                             Portable::Items{Portable(Portable::Kind::Str, state->error.message)});
            }
            if (!vm.allowed(Capability::Output)) {
                state->captured_out = vm.captured_stdout();
                state->captured_err = vm.captured_stderr();
            }
        }
    }  // the VM joins the threads it started
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        // the VM of the thread is over: the end of the program does not stop it any more
        state->vm.reset();
        state->status = ThreadState::Status::Done;
        state->joiners.post_all();
    }
    state->finished.notify_all();
}

// the module and qualified name of a callable a thread can find by name
void target_of(VM& vm, TValue target, ThreadJob& job, bool has_source) {
    if (target.is<String>()) {
        std::string const& text  = target.as<String>()->data;
        std::size_t        colon = text.find(':');
        if (colon != std::string::npos) {
            job.module   = text.substr(0, colon);
            job.qualname = text.substr(colon + 1);
        } else if (has_source) {
            job.module   = "__mp_main__";
            job.qualname = text;
        } else {
            vm.raise(vm.b.ValueError, "a target given by name is 'module:function' (or a function of source=)");
        }
        return;
    }
    if (target.is<Native>() && target.as<Native>()->self.is_undef() &&
        (target.as<Native>()->owner.empty() || target.as<Native>()->owner == "builtins")) {
        job.module   = "builtins";
        job.qualname = target.as<Native>()->name;
        return;
    }
    if (!target.is<Closure>() && !target.is<Class>()) {
        vm.raise(vm.b.TypeError, "cannot run a '" + vm.type_name(target) +
                                     "' object in a thread: the target is a function defined at the top "
                                     "level of a module, found by name in the new VM");
    }
    TValue module   = vm.getattr(target, vm.names.__module__);
    TValue qualname = vm.getattr(target, vm.names.__qualname__);
    if (!module.is<String>() || !qualname.is<String>()) {
        vm.raise(vm.b.TypeError, "cannot run this function in a thread: it has no __module__ / __qualname__");
    }
    job.module   = module.as<String>()->data;
    job.qualname = qualname.as<String>()->data;
    if (job.qualname.find('<') != std::string::npos) {
        vm.raise(vm.b.TypeError, "cannot run '" + job.qualname +
                                     "' in a thread: only the functions defined at the top level of a "
                                     "module (or in a class) can be found by name in the new VM");
    }
    if (job.module == "__main__") {
        job.module = "__mp_main__";
    }
}

std::vector<std::string> string_list(VM& vm, TValue list) {
    std::vector<std::string> out;
    if (list.is<List>()) {
        for (TValue const& item: list.as<List>()->items) {
            if (item.is<String>()) {
                out.push_back(item.as<String>()->data);
            }
        }
    }
    return out;
}

TValue thread_ctor(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "Thread", 0, 3);
    TValue target = arg(args, 0, "target");
    if (target.is_undef()) {
        vm.raise(vm.b.TypeError, "Thread() missing required argument 'target'");
    }
    TValue targs  = arg(args, 1, "args");
    TValue kwargs = arg(args, 2, "kwargs");
    TValue name   = arg(args, 99, "name");
    TValue source = arg(args, 99, "source");

    auto       state = std::make_shared<ThreadState>();
    ThreadJob& job   = state->job;
    bool       has_source = !source.is_undef() && !source.is_none();
    if (has_source && !source.is<String>()) {
        vm.raise(vm.b.TypeError, "source must be a str");
    }
    target_of(vm, target, job, has_source);

    if (targs.is_undef() || targs.is_none()) {
        job.args = Portable(Portable::Kind::Tuple, Portable::Items{});
    } else if (targs.is<Tuple>() || targs.is<List>()) {
        Pin  pin(vm, {targs});
        TValue tuple = targs.is<Tuple>() ? targs : obj(vm.new_tuple(targs.as<List>()->items));
        pin.add(tuple);
        job.args = to_portable(vm, tuple);
    } else {
        vm.raise(vm.b.TypeError, "args must be a tuple or a list, not '" + vm.type_name(targs) + "'");
    }
    if (kwargs.is_undef() || kwargs.is_none()) {
        job.kwargs = Portable(Portable::Kind::Dict, Portable::Items{});
    } else if (kwargs.is<Dict>()) {
        job.kwargs = to_portable(vm, kwargs);
        Portable::Items const& items = job.kwargs.items();
        for (std::size_t i = 0; i < items.size(); i += 2) {
            if (items[i].kind != Portable::Kind::Str) {
                vm.raise(vm.b.TypeError, "keywords must be strings");
            }
        }
    } else {
        vm.raise(vm.b.TypeError, "kwargs must be a dict, not '" + vm.type_name(kwargs) + "'");
    }

    if (has_source) {
        job.main_source = source.as<String>()->data;
        job.main_file   = "<thread source>";
    } else {
        job.main_source = vm.main_source;
        job.main_file   = vm.main_file;
    }
    if (job.module == "__mp_main__" && job.main_source.empty()) {
        vm.raise(vm.b.ValueError, "cannot run '" + job.qualname +
                                      "' in a thread: the main module has no source (give source=)");
    }

    job.caps         = vm.capabilities;
    job.loaders      = vm.loaders;
    job.path         = vm.sys_ready ? string_list(vm, vm.sys_attr("path")) : vm.path;
    job.argv         = vm.sys_ready ? string_list(vm, vm.sys_attr("argv")) : vm.argv;
    job.loop_backend = vm.loop_backend;
    job.gc_stress    = vm.gc_stress;
    job.max_depth    = vm.max_depth;
    job.step_limited     = vm.step_limited;
    // the budget of the run this thread is started by (VM::step_budget_total, the budget of the
    // sandbox): the thread spends the budget of the run, not what its VM had left of it
    job.step_budget       = vm.step_budget_total != 0 ? vm.step_budget_total : vm.step_budget;
    job.step_budget_total = vm.step_budget_total;
    // the steps of the run (VM::steps_left): the thread spends the steps its parent has left,
    // the parent spends the ones the thread has left
    job.steps_left = vm.steps_left;
    job.time_limit       = vm.time_limit;
    job.memory_cap       = vm.memory_cap;
    job.max_output       = vm.max_output;
    job.max_object_size  = vm.max_object_size;
    job.optimize     = vm.optimize;
    // the coverage of the parent (rvm/coverage.h): the thread measures into the same record. The
    // writers lock `Coverage::mutex` (coverage.h), so the thread and the parent
    // may compile and snapshot at the same time
    job.coverage = vm.coverage;

    if (!name.is_undef() && !name.is_none()) {
        state->name = vm.to_str(name);
    } else {
        // numbered in the VM (threads._count)
        Dict*   g     = vm.import("threads", nullptr).as<Module>()->globals;
        TValue  key   = vm.str("_count");
        TValue* count = g->table.find(key);
        int64_t n     = count != nullptr && count->is_integral() ? count->as_int() + 1 : 1;
        g->table.set(key, TValue::integer(n));
        state->name = "Thread-" + std::to_string(n) + " (" + job.qualname + ")";
    }
    return new_handle(vm, "Thread", state);
}

void start_thread(VM& vm, std::shared_ptr<ThreadState> const& state) {
    vm.require(Capability::Threads, "starting a thread");
    if (!has_threads) {
        vm.raise(vm.b.RuntimeError, "threads are not available in this build (WebAssembly without pthreads)");
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->status != ThreadState::Status::New) {
            vm.raise(vm.b.RuntimeError, "threads can only be started once");
        }
        state->status = ThreadState::Status::Running;
        state->ident  = next_ident.fetch_add(1);
    }
    try {
        std::lock_guard<std::mutex> lock(state->join_mutex);
        // the thread holds the joiner itself: the state is kept alive by the OS thread until it
        // is over, so a joiner the program started and never joined does not keep it alive for
        // ever (the OS thread of a thread that loops for ever is joined at the end of the program)
        auto joiner = std::make_shared<ThreadState::Joiner>(state);
        state->joiner = joiner;
        state->thread = std::thread(thread_main, state);
        // the thread is joined when the thread that started it is over (join_pending_threads).
        // A thread that never finishes must not hang that end: when the run of the program has a
        // wall time limit (VM::time_limit) the thread is stopped by that deadline, and a run
        // without one is left to the bound below (join_bounded, read against the steps the thread
        // has left of the budget it shares with the program that started it). A thread that loops
        // for ever is started by a program that joins it: the join ends when the budget of the
        // program is spent (thread_join), and the thread is stopped by the same budget
        pending_joiners().push_back(std::move(joiner));
    } catch (std::system_error const& err) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->status = ThreadState::Status::New;
        vm.raise(vm.b.RuntimeError, std::string("can't start new thread: ") + err.what());
    }
}

TValue thread_start(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "start");
    m.count(vm, 0, 0);
    start_thread(vm, state_of<ThreadState>(vm, m.self, "Thread", "start"));
    return m.self;
}

TValue thread_join(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "join");
    m.count(vm, 0, 1);
    auto   st      = state_of<ThreadState>(vm, m.self, "Thread", "join");
    double timeout = timeout_arg(vm, m.get(0, "timeout"));
    {
        std::unique_lock<std::mutex> lock(st->mutex);
        if (st->status == ThreadState::Status::New) {
            lock.unlock();
            vm.raise(vm.b.RuntimeError, "cannot join thread before it is started");
        }
        if (st->ident == current_ident()) {
            lock.unlock();
            vm.raise(vm.b.RuntimeError, "cannot join current thread");
        }
        if (!wait_until(vm, st->finished, lock, timeout,
                        [&]() { return st->status == ThreadState::Status::Done; }, "join")) {
            // the thread is still running and the wait is over: the program that waits for it is
            // not waited for here, so the thread is stopped by the budget it shares with it
            // (VM::steps_left, ThreadJob::steps_left) and the join ends. A join with a timeout of
            // its own gives the wait up and returns None, as CPython's does: the thread is left
            // to finish on its own and is joined by the next join (is_alive() says whether it is
            // done), or by the end of the program
            if (timeout >= 0) {
                lock.unlock();
                return TValue{};
            }
            // the wait of the program is over and the program has no limit of its own: it waits
            // for ever (wait_until above), so it never gets here. A limit of its own stopped the
            // program: the thread is stopped by the budget it shares with it, and the program is
            // stopped by that limit too (LimitError, not a python RuntimeError: no `except`
            // clause of the guest catches it). Which limit it was is the one of the thread: the
            // join carries it to the host (RunResult::limit)
            rvm::StopReason reason = rvm::StopReason::Finished;
            std::string     message;
            {
                std::lock_guard<std::mutex> guard(st->mutex);
                if (st->limited) {
                    reason  = st->limit_reason;
                    message = st->limit_error;
                }
            }
            lock.unlock();
            if (reason != rvm::StopReason::Finished) {
                // the thread spent the shared budget of the program: the run of the program is
                // out of steps too, and its own message is the one of the step budget
                if (message.empty()) {
                    message = RunResult::step_budget_message();
                }
                vm.limit_hit(reason, std::move(message));
            }
            vm.budget_exhausted();
        }
    }

    // a limit of the run stopped the thread: the same LimitError is thrown here, so the run of
    // the program reports the reason of the limit (Budget, Time, Memory, ...) and not a python
    // RuntimeError the guest could catch
    rvm::StopReason thread_limit = rvm::StopReason::Finished;
    std::string     thread_error;
    {
        std::lock_guard<std::mutex> lock(st->mutex);
        if (st->limited) {
            thread_limit = st->limit_reason;
            thread_error = st->limit_error;
        }
    }
    if (thread_limit != rvm::StopReason::Finished) {
        vm.limit_hit(thread_limit, thread_error);
    }

    std::string out, err;
    {
        std::lock_guard<std::mutex> lock(st->mutex);
        if (!st->output_written) {
            st->output_written = true;
            out                = std::move(st->captured_out);
            err                = std::move(st->captured_err);
        }
    }
    // the OS thread is over: its native state (the VM of the thread, its output buffers) is
    // released here, as python releases the state of a thread it joined
    st->join_native();
    if (!out.empty() && vm.out != nullptr) {
        *vm.out << out;
    }
    if (!err.empty() && vm.err != nullptr) {
        *vm.err << err;
    }
    // the result is read only once the thread is done
    if (st->ok) {
        return from_portable(vm, st->result);
    }
    vm.raise_value(from_portable_exception(vm, st->error));
}

// _watch(id): posts `id` to the loop of this VM when the thread ends; False when it has ended
TValue thread_watch(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_watch");
    m.count(vm, 1, 2);  // (id, writing): the signature of Channel._watch
    auto    st    = state_of<ThreadState>(vm, m.self, "Thread", "_watch");
    int64_t id    = watch_id(vm, m);
    auto    inbox = inbox_of(vm);

    std::unique_lock<std::mutex> lock(st->mutex);
    if (st->status == ThreadState::Status::New) {
        lock.unlock();
        vm.raise(vm.b.RuntimeError, "cannot join thread before it is started");
    }
    if (st->status == ThreadState::Status::Done) {
        return TValue::boolean(false);
    }
    st->joiners.add(std::move(inbox), id);
    return TValue::boolean(true);
}

TValue thread_unwatch(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "_unwatch");
    m.count(vm, 1, 1);
    auto    st    = state_of<ThreadState>(vm, m.self, "Thread", "_unwatch");
    int64_t id    = watch_id(vm, m);
    auto    inbox = inbox_of(vm);

    std::lock_guard<std::mutex> lock(st->mutex);
    st->joiners.remove(inbox.get(), id);
    return TValue::none();
}

TValue thread_join_async(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "join_async");
    m.count(vm, 0, 0);
    state_of<ThreadState>(vm, m.self, "Thread", "join_async");
    return asyncio_helper(vm, "_thread_join", {m.self});
}

TValue thread_is_alive(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "is_alive");
    auto                        st = state_of<ThreadState>(vm, m.self, "Thread", "is_alive");
    std::lock_guard<std::mutex> lock(st->mutex);
    return TValue::boolean(st->status == ThreadState::Status::Running);
}

TValue thread_ident(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "ident");
    auto                        st = state_of<ThreadState>(vm, m.self, "Thread", "ident");
    std::lock_guard<std::mutex> lock(st->mutex);
    return st->status == ThreadState::Status::New ? TValue::none() : TValue::integer(int64_t(st->ident));
}

TValue thread_name(VM& vm, TValue bound, CallArgs const& args) {
    Method m(vm, bound, args, "name");
    auto   st = state_of<ThreadState>(vm, m.self, "Thread", "name");
    return vm.str(st->name);
}

TValue thread_traceback(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "traceback");
    auto                        st = state_of<ThreadState>(vm, m.self, "Thread", "traceback");
    std::lock_guard<std::mutex> lock(st->mutex);
    if (st->status != ThreadState::Status::Done || st->ok) {
        return TValue::none();
    }
    return vm.str(st->error.traceback);
}

TValue thread_repr(VM& vm, TValue bound, CallArgs const& args) {
    Method                      m(vm, bound, args, "__repr__");
    auto                        st = state_of<ThreadState>(vm, m.self, "Thread", "__repr__");
    std::lock_guard<std::mutex> lock(st->mutex);
    const char* status = st->status == ThreadState::Status::New       ? "initial"
                         : st->status == ThreadState::Status::Running ? "started"
                                                                      : "stopped";
    return vm.str("<threads.Thread(" + st->name + ", " + status + ")>");
}

// threads.spawn(target, *args, **kwargs): a started Thread
TValue fn_spawn(VM& vm, TValue, CallArgs const& args) {
    if (args.npos < 1) {
        vm.raise(vm.b.TypeError, "spawn() missing the target");
    }
    Pin    pin(vm, {});
    Tuple* targs = vm.new_tuple(std::vector<TValue>(args.pos + 1, args.pos + args.npos));
    pin.add(obj(targs));
    Dict* kwargs = vm.new_dict();
    pin.add(obj(kwargs));
    for (int i = 0; i < args.nkw; i++) {
        kwargs->table.set(args.kwnames[std::size_t(i)], args.kw[i]);
    }
    TValue   values[] = {args.pos[0], obj(targs), obj(kwargs)};
    CallArgs ctor;
    ctor.pos       = values;
    ctor.npos      = 3;
    TValue thread  = thread_ctor(vm, TValue::undef(), ctor);
    pin.add(thread);
    start_thread(vm, std::dynamic_pointer_cast<ThreadState>(thread.as<Instance>()->native));
    return thread;
}

// the bootstrap of a thread's VM: runs the target, keeps its result or exception
TValue fn_run_thread(VM& vm, TValue, CallArgs const&) {
    GCSafe       safe(vm);
    ThreadState* st = running_job;
    if (st == nullptr) {
        vm.raise(vm.b.RuntimeError, "_run_thread() is the bootstrap of the threads");
    }
    running_job      = nullptr;
    ThreadJob& job   = st->job;
    try {
        Pin    pin(vm, {});
        TValue fn;
        TValue fargs, fkwargs;
        {
            NoGC guard(vm);
            if (job.module == "builtins") {
                TValue* found = vm.builtins->table.find(vm.str(job.qualname));
                if (found == nullptr) {
                    vm.raise(vm.b.AttributeError, "module 'builtins' has no attribute '" + job.qualname + "'");
                }
                fn = *found;
            } else {
                fn = vm.import(job.module, nullptr);
                if (job.module == "__mp_main__") {
                    // the functions of the main module see it as __main__ too
                    vm.modules->table.set(vm.str("__main__"), fn);
                }
                std::size_t start = 0;
                while (true) {
                    std::size_t end  = job.qualname.find('.', start);
                    std::string part = job.qualname.substr(start, end == std::string::npos ? std::string::npos : end - start);
                    fn               = vm.getattr(fn, vm.intern(part));
                    if (end == std::string::npos) {
                        break;
                    }
                    start = end + 1;
                }
            }
            pin.add(fn);
            fargs = from_portable(vm, job.args);
            pin.add(fargs);
            fkwargs = from_portable(vm, job.kwargs);
            pin.add(fkwargs);
        }

        std::vector<TValue> kwvalues;
        std::vector<TValue> kwnames;
        for (auto& e: fkwargs.as<Dict>()->table.entries) {
            if (e.alive) {
                kwnames.push_back(e.key);
                kwvalues.push_back(e.value);
            }
        }
        Tuple* names = vm.new_tuple(kwnames);
        pin.add(obj(names));
        CallArgs call;
        call.pos     = fargs.as<Tuple>()->items.data();
        call.npos    = int(fargs.as<Tuple>()->items.size());
        call.kwnames = names->items.data();
        call.kw      = kwvalues.data();
        call.nkw     = int(kwvalues.size());
        TValue result = vm.call_rooted(fn, call);
        pin.add(result);
        Portable copy = to_portable(vm, result);

        std::lock_guard<std::mutex> lock(st->mutex);
        st->result = std::move(copy);
        st->ok     = true;
    } catch (ScriptError& err) {
        Pin               pin(vm, {err.exception});
        PortableException error = to_portable_exception(vm, err.exception);
        std::lock_guard<std::mutex> lock(st->mutex);
        st->error = std::move(error);
        st->ok    = false;
    } catch (LimitError& limit) {
        // a limit of the run stopped the target (the step budget the thread shares with the
        // program that started it, VM::step): the limit is recorded, not turned into a python
        // RuntimeError the guest could catch. The join of the program throws the same limit
        // (thread_join), so the run reports the reason of the limit and not a `RuntimeError`
        std::lock_guard<std::mutex> lock(st->mutex);
        st->limited      = true;
        st->limit_reason = limit.reason;
        st->limit_error  = limit.message;
    }
    return TValue::none();
}

// =============================================================================
// Shared memory and atomics
// =============================================================================

TValue fn_shared_buffer(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "shared_buffer", 1, 1);
    int64_t size = int_arg(vm, args[0], "size");
    if (size < 0) {
        vm.raise(vm.b.ValueError, "size must be >= 0");
    }
    uint8_t*              data  = nullptr;
    std::shared_ptr<void> owner = new_shared_region(std::size_t(size), data);
    return vm.new_memoryview(buffer::MemoryView::of_memory(data, std::size_t(size), false, owner));
}

TValue fn_is_shared(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "is_shared", 1, 1);
    return TValue::boolean(args[0].is<MemoryView>() && !args[0].as<MemoryView>()->view.released() &&
                           is_shared_region(args[0].as<MemoryView>()->view.keepalive()));
}

// the integer item `index` of a memoryview, for an atomic operation
struct AtomicItem {
    uint8_t*    p        = nullptr;
    std::size_t size     = 0;
    bool        is_signed = false;
};

AtomicItem atomic_item(VM& vm, TValue view, TValue index, bool write, const char* name) {
    if (!view.is<MemoryView>()) {
        vm.raise(vm.b.TypeError, std::string(name) + "() needs a memoryview, not '" + vm.type_name(view) + "'");
    }
    buffer::MemoryView const& mv = view.as<MemoryView>()->view;
    AtomicItem                item;
    try {
        buffer::Format format = mv.view().parsed_format();
        if (format.kind != buffer::Format::Kind::Signed && format.kind != buffer::Format::Kind::Unsigned) {
            vm.raise(vm.b.TypeError, std::string(name) + "() needs a view of integers (format b B h H i I l L q Q n N), not '" +
                                         mv.format() + "'");
        }
        if (write && mv.readonly()) {
            vm.raise(vm.b.TypeError, "cannot modify read-only memory");
        }
        item.p         = mv.item(int_arg(vm, index, "index"));
        item.size      = format.itemsize;
        item.is_signed = format.kind == buffer::Format::Kind::Signed;
    } catch (buffer::Error const& err) {
        Class* cls = err.kind == buffer::ErrorKind::IndexError ? vm.b.IndexError
                     : err.kind == buffer::ErrorKind::TypeError ? vm.b.TypeError
                     : err.kind == buffer::ErrorKind::NotImplementedError ? vm.b.NotImplementedError
                                                                           : vm.b.ValueError;
        vm.raise(cls, err.message);
    }
    if (reinterpret_cast<uintptr_t>(item.p) % item.size != 0) {
        vm.raise(vm.b.ValueError, std::string(name) + "() needs an aligned item");
    }
    return item;
}

// the bits of an int (modulo 2**64)
uint64_t bits_of(VM& vm, TValue v) {
    v = vm.plain(v);
    if (v.is_integral()) {
        return uint64_t(v.as_int());
    }
    if (v.is<Long>()) {
        lython::BigInt low = v.as<Long>()->value & lython::BigInt::from_uint64(~uint64_t(0));
        if (low.fits_int64()) {
            return uint64_t(low.to_int64());
        }
        lython::BigInt high = low - lython::BigInt::from_uint64(uint64_t(1) << 63);
        return uint64_t(high.to_int64()) + (uint64_t(1) << 63);
    }
    vm.raise(vm.b.TypeError, "an integer is required, not '" + vm.type_name(v) + "'");
}

// the python int of the bits of an item
TValue int_of(VM& vm, AtomicItem const& item, uint64_t bits) {
    if (item.size < 8) {
        uint64_t mask = (uint64_t(1) << (item.size * 8)) - 1;
        bits &= mask;
        if (item.is_signed && (bits >> (item.size * 8 - 1)) != 0) {
            return TValue::integer(int64_t(bits | ~mask));
        }
        return TValue::integer(int64_t(bits));
    }
    if (item.is_signed || bits <= uint64_t(INT64_MAX)) {
        return TValue::integer(int64_t(bits));
    }
    return vm.make_int(lython::BigInt::from_uint64(bits));
}

enum class AtomicOp
{
    Load,
    Store,
    Exchange,
    Add,
    Sub,
    And,
    Or,
    Xor,
};

// std::atomic<T> over the item's memory (a lock-free atomic of an integer has its size and
// alignment): the same code with every compiler
template <typename T>
uint64_t apply(T* p, AtomicOp op, uint64_t value) {
    T             v = T(value);
    std::atomic<T>* a = reinterpret_cast<std::atomic<T>*>(p);
    switch (op) {
    case AtomicOp::Load: return uint64_t(a->load());
    case AtomicOp::Store: a->store(v); return uint64_t(v);
    case AtomicOp::Exchange: return uint64_t(a->exchange(v));
    case AtomicOp::Add: return uint64_t(a->fetch_add(v));
    case AtomicOp::Sub: return uint64_t(a->fetch_sub(v));
    case AtomicOp::And: return uint64_t(a->fetch_and(v));
    case AtomicOp::Or: return uint64_t(a->fetch_or(v));
    case AtomicOp::Xor: return uint64_t(a->fetch_xor(v));
    }
    return 0;
}

uint64_t apply(AtomicItem const& item, AtomicOp op, uint64_t value) {
    switch (item.size) {
    case 1: return apply(reinterpret_cast<uint8_t*>(item.p), op, value);
    case 2: return apply(reinterpret_cast<uint16_t*>(item.p), op, value);
    case 4: return apply(reinterpret_cast<uint32_t*>(item.p), op, value);
    default: return apply(reinterpret_cast<uint64_t*>(item.p), op, value);
    }
}

template <typename T>
uint64_t compare_exchange(T* p, uint64_t expected, uint64_t desired) {
    T e = T(expected);
    reinterpret_cast<std::atomic<T>*>(p)->compare_exchange_strong(e, T(desired));
    return uint64_t(e);
}

uint64_t compare_exchange(AtomicItem const& item, uint64_t expected, uint64_t desired) {
    switch (item.size) {
    case 1: return compare_exchange(reinterpret_cast<uint8_t*>(item.p), expected, desired);
    case 2: return compare_exchange(reinterpret_cast<uint16_t*>(item.p), expected, desired);
    case 4: return compare_exchange(reinterpret_cast<uint32_t*>(item.p), expected, desired);
    default: return compare_exchange(reinterpret_cast<uint64_t*>(item.p), expected, desired);
    }
}

template <AtomicOp op>
TValue fn_atomic(VM& vm, TValue, CallArgs const& args) {
    static char const* const names[] = {"atomic_load", "atomic_store", "atomic_exchange", "atomic_add",
                                        "atomic_sub",  "atomic_and",   "atomic_or",       "atomic_xor"};
    const char*              name    = names[int(op)];
    int                      nargs   = op == AtomicOp::Load ? 2 : 3;
    count_args(vm, args, name, nargs, nargs);
    AtomicItem item  = atomic_item(vm, args[0], args[1], op != AtomicOp::Load, name);
    uint64_t   value = op == AtomicOp::Load ? 0 : bits_of(vm, args[2]);
    return int_of(vm, item, apply(item, op, value));
}

TValue fn_atomic_compare_exchange(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "atomic_compare_exchange", 4, 4);
    AtomicItem item     = atomic_item(vm, args[0], args[1], true, "atomic_compare_exchange");
    uint64_t   expected = bits_of(vm, args[2]);
    uint64_t   desired  = bits_of(vm, args[3]);
    return int_of(vm, item, compare_exchange(item, expected, desired));
}

TValue fn_atomic_fence(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "atomic_fence", 0, 0);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    return TValue::none();
}

// wait / notify: the waiters of an address in buckets (process wide: the memory is shared)
struct Waiter {
    uintptr_t               addr  = 0;
    bool                    woken = false;
    std::condition_variable cv;
};

struct WaitBucket {
    std::mutex         mutex;
    std::list<Waiter*> waiters;
};

WaitBucket& bucket_of(uintptr_t addr) {
    static WaitBucket buckets[64];
    return buckets[(addr >> 3) % 64];
}

TValue fn_atomic_wait(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "atomic_wait", 3, 4);
    AtomicItem item     = atomic_item(vm, args[0], args[1], false, "atomic_wait");
    uint64_t   expected = bits_of(vm, args[2]);
    double     timeout  = timeout_arg(vm, arg(args, 3, "timeout"));
    uint64_t   mask     = item.size < 8 ? (uint64_t(1) << (item.size * 8)) - 1 : ~uint64_t(0);

    uintptr_t                    addr   = reinterpret_cast<uintptr_t>(item.p);
    WaitBucket&                  bucket = bucket_of(addr);
    std::unique_lock<std::mutex> lock(bucket.mutex);
    if ((apply(item, AtomicOp::Load, 0) & mask) != (expected & mask)) {
        return vm.str("not-equal");
    }
    Waiter waiter;
    waiter.addr = addr;
    bucket.waiters.push_back(&waiter);
    bool woken = wait_until(vm, waiter.cv, lock, timeout, [&]() { return waiter.woken; }, "atomic_wait");
    if (!woken) {
        bucket.waiters.remove(&waiter);
        return vm.str("timed-out");
    }
    return vm.str("ok");
}

TValue fn_atomic_notify(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "atomic_notify", 2, 3);
    AtomicItem item  = atomic_item(vm, args[0], args[1], false, "atomic_notify");
    TValue     count = arg(args, 2, "count");
    int64_t    limit = count.is_undef() || count.is_none() ? INT64_MAX : int_arg(vm, count, "count");

    uintptr_t                   addr   = reinterpret_cast<uintptr_t>(item.p);
    WaitBucket&                 bucket = bucket_of(addr);
    std::lock_guard<std::mutex> lock(bucket.mutex);
    int64_t                     woken = 0;
    for (auto it = bucket.waiters.begin(); it != bucket.waiters.end() && woken < limit;) {
        Waiter* w = *it;
        if (w->addr != addr) {
            ++it;
            continue;
        }
        it       = bucket.waiters.erase(it);
        w->woken = true;
        w->cv.notify_one();
        woken += 1;
    }
    return TValue::integer(woken);
}

TValue fn_get_ident(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "get_ident", 0, 0);
    return TValue::integer(int64_t(current_ident()));
}

TValue fn_cpu_count(VM& vm, TValue, CallArgs const& args) {
    count_args(vm, args, "cpu_count", 0, 0);
    unsigned n = has_threads ? std::thread::hardware_concurrency() : 1;
    return TValue::integer(int64_t(n == 0 ? 1 : n));
}

// a read only attribute (a property)
void def_getter(VM& vm, Class* cls, const char* name, NativeFn fn) {
    Native* native = vm.new_native(name, fn);
    native->owner  = cls->name;
    Property* prop = vm.alloc<Property>();
    prop->fget     = obj(native);
    prop->fset     = TValue::none();
    prop->fdel     = TValue::none();
    cls->dict.set(vm.str(name), obj(prop));
}

}  // namespace

// the threads of this thread are joined when the VM of that thread is destroyed (VM::~VM). The
// join is a bound (join_pending_threads, join_bounded): a thread that never finishes is left to
// the OS thread it runs on, so the end of a program does not wait for it.
//
// A thread that is left running does not run the VM of a program that is over: stop_running_threads
// stops the VM of every thread that is still running, so the thread ends with the program instead
// of unwinding a LimitError through the frames of a VM that is gone (a SIGSEGV in
// VM::except_star_reraise, exception_group.cpp)
void join_thread() { join_pending_threads(); }

// the threads of this thread that are still running are stopped: the VM of each of them is over
// (VM::limits_off, VM::budget_exhausted) so the thread ends instead of running the program of a
// VM that is destroyed. Called by the VM that is destroyed (VM::~VM, vm.cpp)
void stop_running_threads() {
    std::vector<std::shared_ptr<ThreadState::Joiner>> joiners;
    joiners.swap(pending_joiners());
    for (std::size_t i = 0;; i++) {
        if (i >= joiners.size()) {
            if (pending_joiners().empty()) {
                break;
            }
            joiners.clear();
            joiners.swap(pending_joiners());
            i = 0;
            continue;
        }
        std::shared_ptr<VM> target;
        {
            std::lock_guard<std::mutex> lock(joiners[i]->state->mutex);
            // the VM of the thread runs the program of its job: it is stopped here, the thread
            // ends with it (the LimitError of budget_exhausted unwinds the target of the thread)
            target = joiners[i]->state->vm;
        }
        if (target != nullptr) {
            target->limits_off = true;
            target->budget_exhausted();
        }
        joiners[i].reset();
    }
}

TValue module_threads(VM& vm, TValue, CallArgs const&) {
    Module* mod = vm.new_module("threads");
    Pin     pin(vm, {obj(mod)});
    Dict*   g   = mod->globals;
    auto    def = [&](const char* name, NativeFn fn, const char* keywords = nullptr) {
        vm.def(g, name, fn, keywords);
    };
    auto new_class = [&](const char* name, std::vector<Class*> bases) {
        Class* cls      = vm.new_class(name, std::move(bases));
        cls->is_builtin = true;
        cls->is_final   = true;
        cls->dict.set(vm.str("__module__"), vm.str("threads"));
        g->table.set(vm.str(name), obj(cls));
        return cls;
    };

    Class* channel         = new_class("Channel", {});
    channel->ctor          = channel_ctor;
    channel->ctor_keywords = "maxsize";
    vm.def(channel, "send", channel_send, "timeout");
    vm.def(channel, "recv", channel_recv, "timeout");
    vm.def(channel, "close", channel_close);
    vm.def(channel, "recv_async", channel_recv_async);
    vm.def(channel, "send_async", channel_send_async);
    vm.def(channel, "_try_recv", channel_try_recv);
    vm.def(channel, "_try_send", channel_try_send);
    vm.def(channel, "_watch", channel_watch, "writing");
    vm.def(channel, "_unwatch", channel_unwatch);
    vm.def(channel, "__iter__", channel_iter);
    vm.def(channel, "__next__", channel_next);
    vm.def(channel, "__len__", channel_len);
    vm.def(channel, "__repr__", channel_repr);
    def_getter(vm, channel, "closed", channel_closed);
    def_getter(vm, channel, "maxsize", channel_maxsize);

    Class* closed = vm.new_class("ChannelClosed", {vm.b.Exception});
    closed->dict.set(vm.str("__module__"), vm.str("threads"));
    g->table.set(vm.str("ChannelClosed"), obj(closed));

    Class* thread         = new_class("Thread", {});
    thread->ctor          = thread_ctor;
    thread->ctor_keywords = "target args kwargs name source";
    vm.def(thread, "start", thread_start);
    vm.def(thread, "join", thread_join, "timeout");
    vm.def(thread, "is_alive", thread_is_alive);
    vm.def(thread, "join_async", thread_join_async);
    vm.def(thread, "_watch", thread_watch);
    vm.def(thread, "_unwatch", thread_unwatch);
    vm.def(thread, "__repr__", thread_repr);
    def_getter(vm, thread, "ident", thread_ident);
    def_getter(vm, thread, "name", thread_name);
    def_getter(vm, thread, "traceback", thread_traceback);

    def("spawn", fn_spawn, "*");
    def("_run_thread", fn_run_thread);
    def("get_ident", fn_get_ident);
    def("cpu_count", fn_cpu_count);
    def("shared_buffer", fn_shared_buffer);
    def("is_shared", fn_is_shared);
    def("atomic_load", fn_atomic<AtomicOp::Load>);
    def("atomic_store", fn_atomic<AtomicOp::Store>);
    def("atomic_exchange", fn_atomic<AtomicOp::Exchange>);
    def("atomic_add", fn_atomic<AtomicOp::Add>);
    def("atomic_sub", fn_atomic<AtomicOp::Sub>);
    def("atomic_and", fn_atomic<AtomicOp::And>);
    def("atomic_or", fn_atomic<AtomicOp::Or>);
    def("atomic_xor", fn_atomic<AtomicOp::Xor>);
    def("atomic_compare_exchange", fn_atomic_compare_exchange);
    def("atomic_wait", fn_atomic_wait, "timeout");
    def("atomic_notify", fn_atomic_notify, "count");
    def("atomic_fence", fn_atomic_fence);
    g->table.set(vm.str("available"), TValue::boolean(has_threads));
    return obj(mod);
}

}  // namespace rvm
}  // namespace lython
