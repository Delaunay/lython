#pragma once

// The event loop of a VM (asyncio): a small backend interface, so asyncio runs on libuv natively
// and on a portable loop where libuv is not available (WebAssembly, builds WITH_LIBUV=0).
//
// Each VM owns its loop (VM::loop, made when the _loop module is first imported): nothing is
// global, VMs running on different threads have their own loops. The loop holds no python value:
// a timer is known by an integer id, the python side (asyncio's event loop) maps the ids to its
// callbacks, which keeps them reachable by the garbage collector.
//
// The python module `_loop` (asyncio.cpp imports it):
//
//  _loop.time()                  monotonic clock (seconds)
//  _loop.timer_start(delay, id)  the timer `id` fires in `delay` seconds
//  _loop.timer_stop(id)
//  _loop.run(block)              runs the loop once (waiting for the next timer when block is
//                                true and a timer is pending), returns the ids of the fired
//                                timers in firing order
//  _loop.pending()               the number of pending timers
//  _loop.backend                 the name of the backend ("libuv", "portable")
//
// Backends (VM::loop_backend selects one, the default is libuv when lython is built with it):
//
//  libuv      uvloop.cpp, the libuv loop (I/O will be added there)
//  portable   std::chrono and a condition variable: timers only

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

struct LoopBackend {
    virtual ~LoopBackend() = default;

    virtual const char* name() const = 0;

    // monotonic clock, in seconds
    virtual double time() = 0;

    // the timer `id` fires after `delay` seconds (a timer with the same id is replaced)
    virtual void        timer_start(int64_t id, double delay) = 0;
    virtual void        timer_stop(int64_t id)                = 0;
    virtual std::size_t pending() const                       = 0;

    // one iteration: fires the timers that are due (waiting for the first one when `block` is
    // true and a timer is pending), appends their ids to `fired` in firing order (deadline, then
    // start order)
    virtual void run_once(bool block, std::vector<int64_t>& fired) = 0;

    // interrupts a blocked run_once, from any thread
    virtual void wakeup() = 0;
};

// the backends lython was built with ("libuv" first when it is available)
std::vector<std::string> loop_backends();

// the backend `name` ("": the default one), null when it is unknown or not built
std::unique_ptr<LoopBackend> make_loop_backend(std::string const& name);

// the backends (uvloop.cpp, loop.cpp); make_libuv_loop is null without libuv
std::unique_ptr<LoopBackend> make_libuv_loop();
std::unique_ptr<LoopBackend> make_portable_loop();

}  // namespace rvm
}  // namespace lython
