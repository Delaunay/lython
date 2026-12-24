//
// The libuv backend of the event loop of a VM (loop.h)
//
// A timer is a uv_timer_t carrying its id; a uv_async_t (unreferenced: it does not keep the
// loop alive) wakes a blocked run_once up from another thread.
//

#include "rvm/loop.h"

#if WITH_LIBUV
#include <uv.h>
#endif

#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace lython {
namespace rvm {

#if WITH_LIBUV

namespace {

struct UVLoop;

struct UVTimer {
    uv_timer_t handle;
    UVLoop*    loop;
    int64_t    id;
};

void close_timer(uv_handle_t* handle) { delete reinterpret_cast<UVTimer*>(handle); }

struct UVLoop: LoopBackend {
    uv_loop_t                                 loop;
    uv_async_t                                wake;
    std::unordered_map<int64_t, UVTimer*>     timers;
    std::vector<int64_t>*                     fired = nullptr;  // the output of run_once

    UVLoop() {
        if (uv_loop_init(&loop) != 0) {
            throw std::runtime_error("cannot initialize the libuv event loop");
        }
        uv_async_init(&loop, &wake, [](uv_async_t*) {});
        uv_unref(reinterpret_cast<uv_handle_t*>(&wake));
    }

    ~UVLoop() override {
        for (auto& entry: timers) {
            uv_timer_stop(&entry.second->handle);
            uv_close(reinterpret_cast<uv_handle_t*>(&entry.second->handle), close_timer);
        }
        timers.clear();
        uv_close(reinterpret_cast<uv_handle_t*>(&wake), nullptr);
        uv_run(&loop, UV_RUN_DEFAULT);  // the close callbacks
        uv_loop_close(&loop);
    }

    const char* name() const override { return "libuv"; }

    double time() override { return double(uv_hrtime()) / 1e9; }

    static void on_timer(uv_timer_t* handle) {
        UVTimer* timer = reinterpret_cast<UVTimer*>(handle);
        UVLoop*  self  = timer->loop;
        if (self->fired != nullptr) {
            self->fired->push_back(timer->id);
        }
        self->timers.erase(timer->id);
        uv_close(reinterpret_cast<uv_handle_t*>(handle), close_timer);
    }

    void timer_start(int64_t id, double delay) override {
        timer_stop(id);
        uint64_t ms = delay <= 0 || std::isnan(delay) ? 0 : uint64_t(std::ceil(delay * 1000.0));

        UVTimer* timer = new UVTimer();
        timer->loop    = this;
        timer->id      = id;
        uv_timer_init(&loop, &timer->handle);
        uv_timer_start(&timer->handle, on_timer, ms, 0);
        timers[id] = timer;
    }

    void timer_stop(int64_t id) override {
        auto found = timers.find(id);
        if (found != timers.end()) {
            uv_timer_stop(&found->second->handle);
            uv_close(reinterpret_cast<uv_handle_t*>(&found->second->handle), close_timer);
            timers.erase(found);
        }
    }

    std::size_t pending() const override { return timers.size(); }

    void run_once(bool block, std::vector<int64_t>& out) override {
        fired = &out;
        uv_run(&loop, block && !timers.empty() ? UV_RUN_ONCE : UV_RUN_NOWAIT);
        fired = nullptr;
    }

    void wakeup() override { uv_async_send(&wake); }
};

}  // namespace

std::unique_ptr<LoopBackend> make_libuv_loop() { return std::make_unique<UVLoop>(); }

#else

std::unique_ptr<LoopBackend> make_libuv_loop() { return nullptr; }

#endif

}  // namespace rvm
}  // namespace lython
