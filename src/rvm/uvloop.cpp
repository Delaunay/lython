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

#include <algorithm>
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
        // uv_timer_start counts from uv_now: the loop time cached by the last uv_run (stale
        // after a while without one) in whole milliseconds, truncated (and on linux possibly a
        // coarse clock, behind uv_hrtime). The timeout is the distance from that cached time to
        // the real deadline (uv_hrtime + delay) rounded up: the timer never fires before the
        // deadline time() measures
        uint64_t ms = 0;
        if (delay > 0 && !std::isnan(delay)) {
            delay             = std::min(delay, 1e9);  // ~31 years, nanoseconds fit in 64 bits
            uint64_t delay_ms = uint64_t(std::ceil(delay * 1000.0));
            uv_update_time(&loop);
            uint64_t deadline_ns = uv_hrtime() + uint64_t(std::ceil(delay * 1e9));
            uint64_t deadline_ms = (deadline_ns + 999999) / 1000000;
            uint64_t now_ms      = uv_now(&loop);
            ms = deadline_ms > now_ms ? deadline_ms - now_ms : 0;
            // both clocks are CLOCK_MONOTONIC (or its coarse variant): anything else is a few
            // milliseconds away from the requested delay
            ms = std::max(ms, delay_ms);
            ms = std::min(ms, delay_ms + 16);
        }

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
