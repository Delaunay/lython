//
// _uv: the libuv event loop of a VM, the base of the asyncio module (asyncio.cpp)
//
// Each VM owns its loop (VM::uv, made when _uv is first imported): nothing is global, VMs
// running in different threads have their own loops. The loop holds no python value: a timer
// is known by an integer id, the python side (asyncio's event loop) maps the ids to its
// callbacks, which keeps them reachable by the garbage collector.
//
//  _uv.time()                  monotonic clock (seconds)
//  _uv.timer_start(delay, id)  the timer `id` fires in `delay` seconds
//  _uv.timer_stop(id)
//  _uv.run(block)              runs the loop once (waiting for the next event when block is
//                              true and a timer is pending), returns the ids of the fired
//                              timers in firing order
//  _uv.pending()               the number of pending timers
//

#include "rvm/object.h"
#include "rvm/vm.h"

#if WITH_LIBUV
#include <uv.h>
#endif

#include <cmath>
#include <unordered_map>

namespace lython {
namespace rvm {

#if WITH_LIBUV

struct UVState {
    uv_loop_t                                 loop;
    std::unordered_map<int64_t, uv_timer_t*> timers;
    std::vector<int64_t>                      fired;
};

struct UVTimer {
    uv_timer_t handle;
    UVState*   state;
    int64_t    id;
};

static void close_timer(uv_handle_t* handle) { delete reinterpret_cast<UVTimer*>(handle); }

static void on_timer(uv_timer_t* handle) {
    UVTimer* timer = reinterpret_cast<UVTimer*>(handle);
    timer->state->fired.push_back(timer->id);
    timer->state->timers.erase(timer->id);
    uv_close(reinterpret_cast<uv_handle_t*>(handle), close_timer);
}

void destroy_uv(UVState* state) {
    if (state == nullptr) {
        return;
    }
    for (auto& entry: state->timers) {
        uv_timer_stop(entry.second);
        uv_close(reinterpret_cast<uv_handle_t*>(entry.second), close_timer);
    }
    state->timers.clear();
    uv_run(&state->loop, UV_RUN_DEFAULT);  // the close callbacks
    uv_loop_close(&state->loop);
    delete state;
}

static UVState* uv_state(VM& vm) {
    if (vm.uv == nullptr) {
        UVState* state = new UVState();
        if (uv_loop_init(&state->loop) != 0) {
            delete state;
            vm.raise(vm.b.RuntimeError, "cannot initialize the libuv event loop");
        }
        vm.uv = state;
    }
    return vm.uv;
}

static TValue uv_time(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 0) {
        vm.raise(vm.b.TypeError, "time() takes no arguments");
    }
    return TValue::number(double(uv_hrtime()) / 1e9);
}

static TValue uv_timer_start_fn(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 2 || !args[1].is_int()) {
        vm.raise(vm.b.TypeError, "timer_start(delay, id)");
    }
    UVState* state = uv_state(vm);
    double   delay = real_value(vm, args[0]);
    int64_t  id    = args[1].as_int();
    uint64_t ms    = delay <= 0 || std::isnan(delay) ? 0 : uint64_t(std::ceil(delay * 1000.0));

    UVTimer* timer = new UVTimer();
    timer->state   = state;
    timer->id      = id;
    uv_timer_init(&state->loop, &timer->handle);
    uv_timer_start(&timer->handle, on_timer, ms, 0);
    state->timers[id] = &timer->handle;
    return TValue::none();
}

static TValue uv_timer_stop_fn(VM& vm, TValue, CallArgs const& args) {
    if (args.npos != 1 || !args[0].is_int()) {
        vm.raise(vm.b.TypeError, "timer_stop(id)");
    }
    UVState* state = uv_state(vm);
    auto     found = state->timers.find(args[0].as_int());
    if (found != state->timers.end()) {
        uv_timer_stop(found->second);
        uv_close(reinterpret_cast<uv_handle_t*>(found->second), close_timer);
        state->timers.erase(found);
    }
    return TValue::none();
}

static TValue uv_run_fn(VM& vm, TValue, CallArgs const& args) {
    UVState* state = uv_state(vm);
    bool     block = args.npos > 0 && vm.truthy(args[0]);
    uv_run(&state->loop, block && !state->timers.empty() ? UV_RUN_ONCE : UV_RUN_NOWAIT);

    std::vector<TValue> ids;
    for (int64_t id: state->fired) {
        ids.push_back(TValue::integer(id));
    }
    state->fired.clear();
    return TValue::object(vm.new_list(std::move(ids)));
}

static TValue uv_pending(VM& vm, TValue, CallArgs const&) {
    return TValue::integer(int64_t(uv_state(vm)->timers.size()));
}

TValue module_uv(VM& vm, TValue, CallArgs const&) {
    uv_state(vm);
    Module* mod = vm.new_module("_uv");
    Pin     pin(vm, {TValue::object(mod)});
    auto    def = [&](const char* name, NativeFn fn) { vm.def(mod->globals, name, fn); };
    def("time", uv_time);
    def("timer_start", uv_timer_start_fn);
    def("timer_stop", uv_timer_stop_fn);
    def("run", uv_run_fn);
    def("pending", uv_pending);
    mod->globals->table.set(vm.str("version"), vm.str(uv_version_string()));
    return TValue::object(mod);
}

#else

void destroy_uv(UVState*) {}

TValue module_uv(VM& vm, TValue, CallArgs const&) {
    vm.raise(vm.b.ImportError, "the _uv module needs libuv (lython was built without it)");
}

#endif

}  // namespace rvm
}  // namespace lython
