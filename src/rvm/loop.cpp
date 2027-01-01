//
// The event loop of a VM: the portable backend, the choice of the backend and the python module
// `_loop` (see loop.h)
//

#include "rvm/loop.h"
#include "rvm/object.h"
#include "rvm/vm.h"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace lython {
namespace rvm {

// The backends without I/O
// -------------------------

int64_t     LoopBackend::tcp_connect(std::string const&, int) { throw LoopIOError{0}; }
int64_t     LoopBackend::tcp_listen(std::string const&, int, int) { throw LoopIOError{0}; }
int64_t     LoopBackend::tcp_accept(int64_t) { throw LoopIOError{0}; }
bool        LoopBackend::io_read(int64_t, std::size_t, std::string&) { throw LoopIOError{0}; }
void        LoopBackend::io_write(int64_t, std::string) { throw LoopIOError{0}; }
std::size_t LoopBackend::io_write_pending(int64_t) { throw LoopIOError{0}; }
void        LoopBackend::io_shutdown(int64_t) { throw LoopIOError{0}; }
void        LoopBackend::io_close(int64_t) { throw LoopIOError{0}; }
bool        LoopBackend::io_watch(int64_t, bool, int64_t) { throw LoopIOError{0}; }
void        LoopBackend::io_unwatch(int64_t, int64_t) { throw LoopIOError{0}; }
int         LoopBackend::io_error(int64_t) { throw LoopIOError{0}; }
void LoopBackend::io_address(int64_t, bool, std::string&, int&) { throw LoopIOError{0}; }

// Portable backend
// ----------------
// The timers ordered by (deadline, start order); run_once waits on a condition variable until
// the first deadline (or a wakeup)

namespace {

using Clock = std::chrono::steady_clock;

double clock_seconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

// a wait in the host of `vm` (VM::loop_host, not null): its state is the VM's, used by the
// thread running the VM only
void wait_on_host(VM& vm, double seconds) {
    vm.loop_host.host->wait(vm, seconds);
    vm.loop_host.last_yield = clock_seconds();
}

struct PortableLoop: LoopBackend {
    using Key = std::pair<Clock::time_point, uint64_t>;

    std::map<Key, int64_t>           queue;   // (deadline, order) -> id
    std::unordered_map<int64_t, Key> timers;  // id -> its key in the queue
    uint64_t                         order = 0;

    bool woken = false;  // under the inbox mutex

    // the "host" backend: the host of this VM (VM::loop_host) does the waits
    VM* vm = nullptr;
    // the backend this loop is ("host" with a host, "portable" without): the name of the loop is
    // what it is, not the VM it was made for
    bool host_backend = false;

    explicit PortableLoop(VM* vm = nullptr, bool host_backend = false):
        vm(vm), host_backend(host_backend) {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->wake = [this]() { inbox_->cond.notify_all(); };
    }

    ~PortableLoop() override {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->wake = nullptr;
    }

    const char* name() const override { return host_backend ? "host" : "portable"; }

    double time() override {
        return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    }

    void timer_start(int64_t id, double delay) override {
        timer_stop(id);
        if (delay < 0 || std::isnan(delay)) {
            delay = 0;
        }
        // like libuv: a millisecond resolution, rounded up
        auto ms       = std::chrono::milliseconds(int64_t(std::ceil(std::min(delay, 1e12) * 1000.0)));
        Key  key      = {Clock::now() + ms, order++};
        queue[key]    = id;
        timers[id]    = key;
    }

    void timer_stop(int64_t id) override {
        auto found = timers.find(id);
        if (found != timers.end()) {
            queue.erase(found->second);
            timers.erase(found);
        }
    }

    std::size_t pending() const override { return timers.size(); }

    void run_once(bool block, std::vector<int64_t>& fired) override {
        if (vm != nullptr && vm->loop_host.host != nullptr) {
            // the "host" backend: the host of this VM does the waits (host_wait below)
            host_wait(block);
        } else {
            std::unique_lock<std::mutex> lock(inbox_->mutex);
            auto ready = [&]() { return woken || !inbox_->posted.empty(); };
            if (block && !ready()) {
                // the deadline of the run ends the wait of a sandbox: a VM with no wall time limit
                // waits as long as its program asks (VM::wait_deadline is then the epoch)
                std::chrono::steady_clock::time_point until =
                    vm != nullptr ? vm->wait_deadline() : std::chrono::steady_clock::time_point{};
                bool bounded = until.time_since_epoch().count() != 0;
                if (!queue.empty()) {
                    Clock::time_point timer = queue.begin()->first.first;
                    if (bounded && until < timer) {
                        timer = until;
                    }
                    inbox_->cond.wait_until(lock, timer, ready);
                } else if (bounded) {
                    // only the deadline, a post or a wakeup ends this wait
                    inbox_->cond.wait_until(lock, until, ready);
                } else if (loop_has_threads()) {
                    // only a post or a wakeup (from another thread) ends this wait
                    inbox_->cond.wait(lock, ready);
                }
            }
            woken = false;
        }
        if (vm != nullptr) {
            // the wall time of the VM (VM::time_limit): the deadline of the run ends the wait, so
            // an `await asyncio.sleep(1000)` of a sandbox does not wait for its timer. The steps
            // of the run are spent here too: the loop of a sandbox returns to a safe point every
            // iteration (VM::check_limits)
            vm->check_limits();
            vm->check_deadline(vm->wait_deadline());
        }
        Clock::time_point now = Clock::now();
        while (!queue.empty() && queue.begin()->first.first <= now) {
            int64_t id = queue.begin()->second;
            queue.erase(queue.begin());
            timers.erase(id);
            fired.push_back(id);
        }
        drain(fired);
    }

    // the host returns to its own event loop while the VM waits for the first timer, or for the
    // operations of the host (busy), or yields when the loop does not wait; without timers nor
    // host operations nothing could end the wait of a build without threads: it returns (asyncio
    // raises its RuntimeError)
    void host_wait(bool block) {
        bool ready;
        {
            std::lock_guard<std::mutex> lock(inbox_->mutex);
            ready = woken || !inbox_->posted.empty();
            woken = false;
        }
        if (!block || ready) {
            loop_yield(*vm);
            return;
        }
        if (!queue.empty()) {
            double left = std::chrono::duration<double>(queue.begin()->first.first - Clock::now()).count();
            wait_on_host(*vm, std::max(left, 0.0));
        } else if (vm->loop_host.host->busy()) {
            wait_on_host(*vm, -1.0);
        } else if (loop_has_threads()) {
            wait_on_host(*vm, 0.0);
        } else {
            loop_yield(*vm);
        }
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        woken = false;
    }

    void wakeup() override {
        {
            std::lock_guard<std::mutex> lock(inbox_->mutex);
            woken = true;
        }
        inbox_->cond.notify_all();
    }
};

}  // namespace

std::unique_ptr<LoopBackend> make_portable_loop(VM* vm) { return std::make_unique<PortableLoop>(vm, false); }

std::unique_ptr<LoopBackend> make_host_loop(VM& vm) {
    if (vm.loop_host.host == nullptr) {
        return nullptr;
    }
    return std::make_unique<PortableLoop>(&vm, true);
}

void loop_sleep(VM& vm, double seconds) {
    // the wall time of the VM (VM::time_limit): the sleep ends at the deadline of the run
    std::chrono::steady_clock::time_point deadline = vm.wait_deadline();
    if (vm.loop_host.host == nullptr) {
        // the deadline caps the sleep: it never sleeps longer than what was asked, and a sleep
        // that reaches the deadline ends it (check_deadline below raises StopReason::Time)
        std::chrono::steady_clock::time_point until =
            std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                   std::chrono::duration<double>(std::max(seconds, 0.0)));
        if (deadline.time_since_epoch().count() != 0 && deadline < until) {
            until = deadline;
        }
        std::this_thread::sleep_until(until);
        vm.check_deadline(deadline);
        return;
    }
    // the host may return early (a post for an event loop): sleep() waits the whole time
    double end = clock_seconds() + seconds;
    do {
        wait_on_host(vm, std::max(end - clock_seconds(), 0.0));
        vm.check_deadline(deadline);
    } while (clock_seconds() < end);
}

void loop_yield(VM& vm) {
    // the clock is read every 16 calls (a print is ~0.5us in wasm, the clock a call to JS)
    VMLoopHost& host = vm.loop_host;
    if (host.host == nullptr || (++host.calls & 15) != 0) {
        return;
    }
    double now = clock_seconds();
    if (host.last_yield < 0) {
        host.last_yield = now;  // the first slice starts with the first check
    }
    if (now - host.last_yield >= host.host->slice) {
        wait_on_host(vm, 0.0);
    }
}

bool loop_has_threads() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return false;
#else
    return true;
#endif
}

std::vector<std::string> loop_backends(VM const* vm) {
    std::vector<std::string> names;
#if WITH_LIBUV
    names.push_back("libuv");
#endif
    names.push_back("portable");
    if (vm != nullptr && vm->loop_host.host != nullptr) {
        names.push_back("host");
    }
    return names;
}

std::unique_ptr<LoopBackend> make_loop_backend(std::string const& name, VM* vm) {
    std::string chosen = name.empty() ? loop_backends().front() : name;
    if (chosen == "libuv") {
        return make_libuv_loop(vm);
    }
    if (chosen == "portable") {
        return make_portable_loop(vm);
    }
    if (chosen == "host" && vm != nullptr) {
        return make_host_loop(*vm);
    }
    return nullptr;
}

// The python module _loop
// -----------------------

LoopBackend& loop_of(VM& vm) {
    if (vm.loop == nullptr) {
        // the backend the host asked for, or the one of the host of this VM: a VM whose embedder
        // set VM::loop_host runs the "host" backend (the page of src/wasm/api.cpp does)
        std::string backend = vm.loop_backend;
        if (backend.empty() && vm.loop_host.host != nullptr) {
            // the host of this VM does the waits: the backend of its host is the one that runs
            // (src/wasm/api.cpp sets VM::loop_host and VM::loop_backend before the run)
            backend = vm.loop_backend = "host";
        }
        std::unique_ptr<LoopBackend> loop;
        try {
            loop = make_loop_backend(backend, &vm);
        } catch (std::exception const& e) {
            vm.raise(vm.b.RuntimeError, e.what());
        }
        if (loop == nullptr) {
            std::string names;
            for (std::string const& n: loop_backends(&vm)) {
                names += (names.empty() ? "" : ", ") + n;
            }
            vm.raise(vm.b.ImportError,
                     "no event loop backend '" + backend + "' (available: " + names + ")");
        }
        vm.loop = std::move(loop);
    }
    return *vm.loop;
}

static TValue loop_time(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 0) {
        vm.raise(vm.b.TypeError, "time() takes no arguments");
    }
    return TValue::number(loop_of(vm).time());
}

static TValue loop_timer_start(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2 || !args[1].is_int()) {
        vm.raise(vm.b.TypeError, "timer_start(delay, id)");
    }
    loop_of(vm).timer_start(args[1].as_int(), real_value(vm, args[0]));
    return TValue::none();
}

static TValue loop_timer_stop(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1 || !args[0].is_int()) {
        vm.raise(vm.b.TypeError, "timer_stop(id)");
    }
    loop_of(vm).timer_stop(args[0].as_int());
    return TValue::none();
}

static TValue loop_run(VM& vm, TValue, CallArgs const& args) {
    bool                 block = args.npos > 0 && vm.truthy(args[0]);
    std::vector<int64_t> fired;
    loop_of(vm).run_once(block, fired);

    std::vector<TValue> ids;
    for (int64_t id: fired) {
        ids.push_back(TValue::integer(id));
    }
    return TValue::object(vm.new_list(std::move(ids)));
}

static TValue loop_pending(VM& vm, TValue, CallArgs const&) {
    return TValue::integer(int64_t(loop_of(vm).pending()));
}

// the text python prints for an uncaught exception (asyncio's default exception handler)
static TValue loop_format_exception(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1) {
        vm.raise(vm.b.TypeError, "format_exception(exc)");
    }
    return vm.str(vm.format_uncaught(args[0]));
}

// TCP
// ---

[[noreturn]] static void raise_io(VM& vm, LoopIOError const& e) {
    if (e.code == 0) {
        vm.raise(vm.b.NotImplementedError,
                 std::string("the event loop backend '") + loop_of(vm).name() + "' has no I/O (sockets need libuv)");
    }
    vm.raise_os_error(e.code);
}

static int64_t handle_arg(VM& vm, CallArgs const& args, int i, const char* fn) {
    if (args.npos <= i || !args[i].is_int()) {
        vm.raise(vm.b.TypeError, std::string(fn) + "(): the handle must be an int");
    }
    return args[i].as_int();
}

static std::string host_arg(VM& vm, TValue host) {
    if (host.is_none()) {
        return "";
    }
    if (!host.is<String>()) {
        vm.raise(vm.b.TypeError, "the host must be a str or None, not '" + vm.type_name(host) + "'");
    }
    std::string text = host.as<String>()->data;
    return text == "localhost" ? "127.0.0.1" : text;
}

static int port_arg(VM& vm, TValue port) {
    if (port.is_none()) {
        return 0;
    }
    port = vm.plain(port);
    if (!port.is_int() || port.as_int() < 0 || port.as_int() > 65535) {
        vm.raise(vm.b.ValueError, "the port must be an int in 0..65535");
    }
    return int(port.as_int());
}

static TValue loop_tcp_connect(VM& vm, TValue, CallArgs const& args) {
    vm.require(Capability::Network, "opening a connection");
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "tcp_connect(host, port)");
    }
    std::string host = host_arg(vm, args[0]);
    int         port = port_arg(vm, args[1]);
    try {
        return TValue::integer(loop_of(vm).tcp_connect(host.empty() ? "127.0.0.1" : host, port));
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
}

static TValue loop_tcp_listen(VM& vm, TValue, CallArgs const& args) {
    vm.require(Capability::Network, "listening for connections");
    if (args.npos != 3 || !args[2].is_int()) {
        vm.raise(vm.b.TypeError, "tcp_listen(host, port, backlog)");
    }
    std::string host = host_arg(vm, args[0]);
    int         port = port_arg(vm, args[1]);
    try {
        return TValue::integer(loop_of(vm).tcp_listen(host, port, int(args[2].as_int())));
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
}

static TValue loop_tcp_accept(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "tcp_accept");
    try {
        return TValue::integer(loop_of(vm).tcp_accept(h));
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
}

static TValue loop_io_read(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_read");
    if (args.npos != 2 || !args[1].is_int() || args[1].as_int() <= 0) {
        vm.raise(vm.b.TypeError, "io_read(handle, max)");
    }
    std::string data;
    bool        some;
    try {
        some = loop_of(vm).io_read(h, std::size_t(args[1].as_int()), data);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    return some ? vm.new_bytes(std::move(data)) : TValue::none();
}

static TValue loop_io_write(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_write");
    if (args.npos != 2 || !args[1].is<Bytes>()) {
        vm.raise(vm.b.TypeError, "io_write(handle, bytes)");
    }
    try {
        loop_of(vm).io_write(h, args[1].as<Bytes>()->data);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    return TValue::none();
}

static TValue loop_io_write_pending(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_write_pending");
    try {
        return TValue::integer(int64_t(loop_of(vm).io_write_pending(h)));
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
}

static TValue loop_io_shutdown(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_shutdown");
    try {
        loop_of(vm).io_shutdown(h);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    return TValue::none();
}

static TValue loop_io_close(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_close");
    try {
        loop_of(vm).io_close(h);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    return TValue::none();
}

static TValue loop_io_watch(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_watch");
    if (args.npos != 3 || !args[2].is_int()) {
        vm.raise(vm.b.TypeError, "io_watch(handle, writing, id)");
    }
    try {
        return TValue::boolean(loop_of(vm).io_watch(h, vm.truthy(args[1]), args[2].as_int()));
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
}

static TValue loop_io_unwatch(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_unwatch");
    if (args.npos != 2 || !args[1].is_int()) {
        vm.raise(vm.b.TypeError, "io_unwatch(handle, id)");
    }
    try {
        loop_of(vm).io_unwatch(h, args[1].as_int());
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    return TValue::none();
}

static TValue loop_io_check(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_check");
    int     err;
    try {
        err = loop_of(vm).io_error(h);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    if (err != 0) {
        vm.raise_os_error(err);
    }
    return TValue::none();
}

static TValue loop_io_address(VM& vm, TValue, CallArgs const& args) {
    int64_t h = handle_arg(vm, args, 0, "io_address");
    if (args.npos != 2) {
        vm.raise(vm.b.TypeError, "io_address(handle, peer)");
    }
    std::string host;
    int         port = 0;
    try {
        loop_of(vm).io_address(h, vm.truthy(args[1]), host, port);
    } catch (LoopIOError const& e) {
        raise_io(vm, e);
    }
    Pin    pin(vm, {});
    TValue name = vm.str(host);
    pin.add(name);
    return TValue::object(vm.new_tuple({name, TValue::integer(port)}));
}

TValue module_loop(VM& vm, TValue, CallArgs const&) {
    LoopBackend& loop = loop_of(vm);
    Module*      mod  = vm.new_module("_loop");
    Pin          pin(vm, {TValue::object(mod)});
    auto         def = [&](const char* name, NativeFn fn) { vm.def(mod->globals, name, fn); };
    def("time", loop_time);
    def("timer_start", loop_timer_start);
    def("timer_stop", loop_timer_stop);
    def("run", loop_run);
    def("pending", loop_pending);
    def("format_exception", loop_format_exception);
    def("tcp_connect", loop_tcp_connect);
    def("tcp_listen", loop_tcp_listen);
    def("tcp_accept", loop_tcp_accept);
    def("io_read", loop_io_read);
    def("io_write", loop_io_write);
    def("io_write_pending", loop_io_write_pending);
    def("io_shutdown", loop_io_shutdown);
    def("io_close", loop_io_close);
    def("io_watch", loop_io_watch);
    def("io_unwatch", loop_io_unwatch);
    def("io_check", loop_io_check);
    def("io_address", loop_io_address);
    mod->globals->table.set(vm.str("backend"), vm.str(loop.name()));
    mod->globals->table.set(vm.str("threads"), TValue::boolean(loop_has_threads()));
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
