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
//  _loop.run(block)              runs the loop once (when block is true: waiting for the next
//                                timer or posted id), returns the ids of the fired timers in
//                                firing order, then the ids posted to the inbox in posting order
//  _loop.pending()               the number of pending timers
//  _loop.backend                 the name of the backend ("libuv", "portable")
//  _loop.format_exception(exc)   the text python prints for an uncaught exception
//
// TCP (libuv only, the Network capability; the portable backend raises NotImplementedError): a
// connection or a listening socket is an integer handle of the backend
//
//  _loop.tcp_connect(host, port) -> handle      connecting (watch it writable: connected)
//  _loop.tcp_listen(host, port, backlog) -> handle
//  _loop.tcp_accept(server) -> handle, -1 when no connection is waiting
//  _loop.io_read(handle, max) -> bytes (b"": the end of the stream), None when nothing is
//                                buffered yet (the backend reads ahead: a buffer of ~1MB)
//  _loop.io_write(handle, data)  queued; io_write_pending(handle) the bytes not sent yet
//  _loop.io_shutdown(handle)     the end of the writes (write_eof)
//  _loop.io_close(handle)        once the pending writes are sent; unknown handles are closed
//  _loop.io_watch(handle, writing, id) -> bool   posts `id` once the handle is readable (data,
//                                the end, an error, a connection to accept) / writable (no
//                                pending write, connected, an error): False when it is now
//  _loop.io_unwatch(handle, id), _loop.io_check(handle) (raises the error of the handle),
//  _loop.io_address(handle, peer) -> (host, port)
// The errors are the OSError subclasses of their errno (ConnectionRefusedError...)
//  _loop.threads                 False when no other thread can post (a build without threads:
//                                a blocking run waiting only for posts would wait forever)
//
// The inbox (LoopInbox) is how other threads wake a loop up: a native object an asyncio task
// waits on (a threads.Channel, a threads.Thread) keeps the inbox of the waiting VM and the id
// the python loop maps to a future, posts the id when it is ready (from any thread, or from the
// loop's own thread: a channel used by two tasks of one VM), the loop returns it from run().
// The inbox outlives its loop (shared): a post to a destroyed loop is dropped.
//
// Backends (VM::loop_backend selects one, the default is libuv when lython is built with it):
//
//  libuv      uvloop.cpp, the libuv loop (I/O will be added there)
//  portable   std::chrono and a condition variable (the inbox's): timers and posts only
//  host       the portable timers, the waits are done by the host of the VM (LoopHost,
//             VM::loop_host): listed for a VM that has one. The JSPI bundle of WebAssembly (lython-jspi.js,
//             src/wasm/api.cpp) suspends the VM and returns to the JS event loop (setTimeout)
//             while a program waits, instead of blocking its thread
//
// The host also does the waits of time.sleep, and is given a chance to run (yield) by the loops
// that do not wait (a busy asyncio loop) and by print, at most every LoopHost::slice seconds:
// the page stays responsive and the output is shown while the program runs.
//
// The input of the process is given the same way (VM::input_host, VMInput in rvm/vm.h): a host
// that suspends the VM while it waits for the line of the program (input(), sys.stdin)

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace lython {
namespace rvm {

// An error of the I/O of a loop: the errno, 0 when the backend has no I/O
struct LoopIOError {
    int code;
};

// The ids posted to a loop by any thread
struct LoopInbox {
    // appends `id` and wakes the loop up (any thread); false when the loop is destroyed
    bool post(int64_t id) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!wake) {
            return false;
        }
        posted.push_back(id);
        wake();
        return true;
    }

    // the backend side: `wake` is called with the mutex held (null once the loop is destroyed)
    std::mutex              mutex;
    std::condition_variable cond;  // the portable backend waits on it
    std::vector<int64_t>    posted;
    std::function<void()>   wake;
};

struct LoopBackend {
    virtual ~LoopBackend() = default;

    // shared with the threads that post to the loop
    std::shared_ptr<LoopInbox> const& inbox() const { return inbox_; }

    virtual const char* name() const = 0;

    // monotonic clock, in seconds
    virtual double time() = 0;

    // the timer `id` fires after `delay` seconds (a timer with the same id is replaced)
    virtual void        timer_start(int64_t id, double delay) = 0;
    virtual void        timer_stop(int64_t id)                = 0;
    virtual std::size_t pending() const                       = 0;

    // one iteration: fires the timers that are due, appends their ids to `fired` in firing
    // order (deadline, then start order), then the ids posted to the inbox. When `block` is
    // true and nothing was posted, it first waits for the first timer, a post or a wakeup (a
    // blocking iteration without any timer waits for a post: without threads it returns)
    virtual void run_once(bool block, std::vector<int64_t>& fired) = 0;

    // interrupts a blocked run_once, from any thread
    virtual void wakeup() = 0;

    // TCP streams (see _loop above): the backends without I/O throw LoopIOError{0}; the errors
    // throw LoopIOError{errno}. The ids of the watches fire in the output of run_once
    virtual int64_t     tcp_connect(std::string const& host, int port);
    virtual int64_t     tcp_listen(std::string const& host, int port, int backlog);
    virtual int64_t     tcp_accept(int64_t server);
    virtual bool        io_read(int64_t handle, std::size_t max, std::string& out);
    virtual void        io_write(int64_t handle, std::string data);
    virtual std::size_t io_write_pending(int64_t handle);
    virtual void        io_shutdown(int64_t handle);
    virtual void        io_close(int64_t handle);
    virtual bool        io_watch(int64_t handle, bool writing, int64_t id);
    virtual void        io_unwatch(int64_t handle, int64_t id);
    virtual int         io_error(int64_t handle);
    virtual void        io_address(int64_t handle, bool peer, std::string& host, int& port);

  protected:
    std::shared_ptr<LoopInbox> inbox_ = std::make_shared<LoopInbox>();

    // moves the posted ids to `out`
    void drain(std::vector<int64_t>& out) {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        out.insert(out.end(), inbox_->posted.begin(), inbox_->posted.end());
        inbox_->posted.clear();
    }
};

struct VM;

// The host of the process that does the waits (see "host" above)
struct LoopHost {
    virtual ~LoopHost() = default;

    // returns after `seconds` (0: as soon as the host's other work ran, < 0: only when woken) or
    // earlier when the host has something for the loop (it posts to the inbox of the VM's loop);
    // `vm` is the waiting VM (its output can be shown)
    virtual void wait(VM& vm, double seconds) = 0;

    // the host has operations that will post to the loop of a VM (a wait without timers can end)
    virtual bool busy() { return false; }

    // the longest a VM runs without yielding to the host (loop_yield)
    double slice = 0.1;
};

// The host of a VM (VM::loop_host), set by the embedder before the VM runs (null: none, the
// backend "host" is not available): each VM has its own (the state of loop_yield is the VM's),
// a host given to several VMs is waited on from the threads that run them. The VMs of
// threads.Thread have none (a thread cannot suspend the host of the VM that started it): their
// backend "host" is the default one
struct VMLoopHost {
    LoopHost* host       = nullptr;
    double    last_yield = -1;  // the clock of the last wait (seconds, < 0: none yet)
    unsigned  calls      = 0;   // the calls of loop_yield (the clock is read every 16)
};

// the waits of time.sleep: the host's when there is one, else the thread sleeps
void loop_sleep(VM& vm, double seconds);

// lets the host run when the VM did not yield for LoopHost::slice seconds (no-op without host)
void loop_yield(VM& vm);

// the loop of `vm`, made with its backend (VM::loop_backend) when it has none (ImportError when
// the backend is unknown)
LoopBackend& loop_of(VM& vm);

// false in a build without threads (WebAssembly without pthreads)
bool loop_has_threads();

// the backends lython was built with ("libuv" first when it is available), and "host" when
// `vm` has a host
std::vector<std::string> loop_backends(VM const* vm = nullptr);

// the backend `name` ("": the default one), null when it is unknown or not built; `vm` is the VM
// the loop is for (the "host" backend needs it)
std::unique_ptr<LoopBackend> make_loop_backend(std::string const& name, VM* vm = nullptr);

// the backends (uvloop.cpp, loop.cpp); make_libuv_loop is null without libuv
std::unique_ptr<LoopBackend> make_libuv_loop(VM* vm = nullptr);
std::unique_ptr<LoopBackend> make_portable_loop(VM* vm = nullptr);
std::unique_ptr<LoopBackend> make_host_loop(VM& vm);

}  // namespace rvm
}  // namespace lython
