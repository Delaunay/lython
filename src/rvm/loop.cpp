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
#include <unordered_map>

namespace lython {
namespace rvm {

// Portable backend
// ----------------
// The timers ordered by (deadline, start order); run_once waits on a condition variable until
// the first deadline (or a wakeup)

namespace {

using Clock = std::chrono::steady_clock;

struct PortableLoop: LoopBackend {
    using Key = std::pair<Clock::time_point, uint64_t>;

    std::map<Key, int64_t>           queue;   // (deadline, order) -> id
    std::unordered_map<int64_t, Key> timers;  // id -> its key in the queue
    uint64_t                         order = 0;

    bool woken = false;  // under the inbox mutex

    PortableLoop() {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->wake = [this]() { inbox_->cond.notify_all(); };
    }

    ~PortableLoop() override {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->wake = nullptr;
    }

    const char* name() const override { return "portable"; }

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
        {
            std::unique_lock<std::mutex> lock(inbox_->mutex);
            auto ready = [&]() { return woken || !inbox_->posted.empty(); };
            if (block && !ready()) {
                if (!queue.empty()) {
                    inbox_->cond.wait_until(lock, queue.begin()->first.first, ready);
                } else if (loop_has_threads()) {
                    // only a post or a wakeup (from another thread) ends this wait
                    inbox_->cond.wait(lock, ready);
                }
            }
            woken = false;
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

    void wakeup() override {
        {
            std::lock_guard<std::mutex> lock(inbox_->mutex);
            woken = true;
        }
        inbox_->cond.notify_all();
    }
};

}  // namespace

std::unique_ptr<LoopBackend> make_portable_loop() { return std::make_unique<PortableLoop>(); }

bool loop_has_threads() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return false;
#else
    return true;
#endif
}

std::vector<std::string> loop_backends() {
    std::vector<std::string> names;
#if WITH_LIBUV
    names.push_back("libuv");
#endif
    names.push_back("portable");
    return names;
}

std::unique_ptr<LoopBackend> make_loop_backend(std::string const& name) {
    std::string chosen = name.empty() ? loop_backends().front() : name;
    if (chosen == "libuv") {
        return make_libuv_loop();
    }
    if (chosen == "portable") {
        return make_portable_loop();
    }
    return nullptr;
}

// The python module _loop
// -----------------------

LoopBackend& loop_of(VM& vm) {
    if (vm.loop == nullptr) {
        std::unique_ptr<LoopBackend> loop;
        try {
            loop = make_loop_backend(vm.loop_backend);
        } catch (std::exception const& e) {
            vm.raise(vm.b.RuntimeError, e.what());
        }
        if (loop == nullptr) {
            std::string names;
            for (std::string const& n: loop_backends()) {
                names += (names.empty() ? "" : ", ") + n;
            }
            vm.raise(vm.b.ImportError,
                     "no event loop backend '" + vm.loop_backend + "' (available: " + names + ")");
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
    mod->globals->table.set(vm.str("backend"), vm.str(loop.name()));
    mod->globals->table.set(vm.str("threads"), TValue::boolean(loop_has_threads()));
    return TValue::object(mod);
}

}  // namespace rvm
}  // namespace lython
