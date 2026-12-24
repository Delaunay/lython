//
// The libuv backend of the event loop of a VM (loop.h)
//
// A timer is a uv_timer_t carrying its id; a TCP stream (a connection or a listening socket) is a
// uv_tcp_t carrying its handle id, the bytes read ahead and the watches of the python loop. A
// uv_async_t wakes a blocked run_once up from another
// thread (a wakeup or a post to the inbox): it is referenced only while run_once blocks, so a
// blocking iteration without timers waits for it.
//

#include "rvm/loop.h"

#if WITH_LIBUV
#include <uv.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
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

// the reading stops while this much is buffered (resumed by io_read)
constexpr std::size_t read_ahead = 1 << 20;

struct UVStream {
    uv_tcp_t tcp;  // first: the handle is the stream
    UVLoop*  loop;
    int64_t  id;
    bool     server    = false;
    bool     connected = false;
    bool     reading   = false;
    bool     eof       = false;
    bool     closing   = false;  // io_close: closed once the pending writes are sent
    bool     closed    = false;  // uv_close called
    int      error     = 0;      // errno
    std::string         buffer;  // read ahead
    std::deque<int64_t> accepted;
    std::size_t         write_pending = 0;
    std::vector<int64_t> read_watches;   // the ids to fire once readable
    std::vector<int64_t> write_watches;  // once writable

    bool readable() const { return error != 0 || !buffer.empty() || eof || !accepted.empty() || closed; }
    bool writable() const { return error != 0 || closed || (connected && write_pending == 0); }
    uv_stream_t* stream() { return reinterpret_cast<uv_stream_t*>(&tcp); }
    uv_handle_t* handle() { return reinterpret_cast<uv_handle_t*>(&tcp); }
};

void close_stream(uv_handle_t* handle) { delete reinterpret_cast<UVStream*>(handle); }

struct UVWrite {
    uv_write_t  req;
    std::string data;
    UVStream*   stream;
};

struct UVConnect {
    uv_connect_t req;
    UVStream*    stream;
};

// the address of host:port (a literal address or a name resolved synchronously)
int resolve(uv_loop_t* loop, std::string const& host, int port, sockaddr_storage& out) {
    std::memset(&out, 0, sizeof(out));
    std::string name = host.empty() ? "0.0.0.0" : host;
    if (uv_ip4_addr(name.c_str(), port, reinterpret_cast<sockaddr_in*>(&out)) == 0) {
        return 0;
    }
    if (uv_ip6_addr(name.c_str(), port, reinterpret_cast<sockaddr_in6*>(&out)) == 0) {
        return 0;
    }
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    uv_getaddrinfo_t req;
    int              err = uv_getaddrinfo(loop, &req, nullptr, name.c_str(), nullptr, &hints);
    if (err != 0) {
        return err;
    }
    if (req.addrinfo == nullptr) {
        uv_freeaddrinfo(req.addrinfo);
        return UV_EAI_NONAME;
    }
    std::memcpy(&out, req.addrinfo->ai_addr, req.addrinfo->ai_addrlen);
    uv_freeaddrinfo(req.addrinfo);
    if (out.ss_family == AF_INET) {
        reinterpret_cast<sockaddr_in*>(&out)->sin_port = htons(uint16_t(port));
    } else {
        reinterpret_cast<sockaddr_in6*>(&out)->sin6_port = htons(uint16_t(port));
    }
    return 0;
}

// a libuv error (negative) as an errno for python; the resolution errors are not errnos
[[noreturn]] void io_fail(int uv_error) {
    if (uv_error <= UV_EAI_ADDRFAMILY && uv_error >= UV_EAI_SOCKTYPE) {
        throw LoopIOError{EINVAL};
    }
    throw LoopIOError{-uv_error};
}

struct UVLoop: LoopBackend {
    uv_loop_t                                 loop;
    uv_async_t                                wake;
    std::unordered_map<int64_t, UVTimer*>     timers;
    std::vector<int64_t>*                     fired = nullptr;  // the output of run_once
    bool                                      woken = false;    // under the inbox mutex
    std::unordered_map<int64_t, UVStream*>    streams;
    int64_t                                   next_stream = 1;
    char                                      read_buffer[65536];

    UVLoop() {
        if (uv_loop_init(&loop) != 0) {
            throw std::runtime_error("cannot initialize the libuv event loop");
        }
        uv_async_init(&loop, &wake, [](uv_async_t*) {});
        uv_unref(reinterpret_cast<uv_handle_t*>(&wake));
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        inbox_->wake = [this]() { uv_async_send(&wake); };
    }

    ~UVLoop() override {
        {
            // no post reaches the async handle once it is closed
            std::lock_guard<std::mutex> lock(inbox_->mutex);
            inbox_->wake = nullptr;
        }
        for (auto& entry: timers) {
            uv_timer_stop(&entry.second->handle);
            uv_close(reinterpret_cast<uv_handle_t*>(&entry.second->handle), close_timer);
        }
        timers.clear();
        for (auto& entry: streams) {
            if (!entry.second->closed) {
                entry.second->closed = true;
                uv_close(entry.second->handle(), close_stream);
            }
        }
        streams.clear();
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
        if (block) {
            // a post made before this check is returned at once; one made after it sends the
            // async handle, which ends the wait of uv_run
            std::lock_guard<std::mutex> lock(inbox_->mutex);
            block = inbox_->posted.empty();
        }
        fired = &out;
        if (block) {
            // UV_RUN_ONCE also returns without any event (to run the close callbacks of the
            // stopped timers...): it runs again until a timer fires, a post or a wakeup
            std::size_t before = out.size();
            uv_ref(reinterpret_cast<uv_handle_t*>(&wake));
            while (true) {
                uv_run(&loop, UV_RUN_ONCE);
                std::lock_guard<std::mutex> lock(inbox_->mutex);
                if (out.size() != before || !inbox_->posted.empty() || woken) {
                    break;
                }
            }
            woken = false;
            uv_unref(reinterpret_cast<uv_handle_t*>(&wake));
        } else {
            uv_run(&loop, UV_RUN_NOWAIT);
        }
        fired = nullptr;
        drain(out);
    }


    // TCP
    // ---

    // the watches fire (in run_once's output) once
    void fire(std::vector<int64_t>& watches) {
        if (fired != nullptr) {
            fired->insert(fired->end(), watches.begin(), watches.end());
        }
        watches.clear();
    }

    void wake_all(UVStream* s) {
        fire(s->read_watches);
        fire(s->write_watches);
    }

    UVStream* new_stream() {
        UVStream* s = new UVStream();
        s->loop     = this;
        s->id       = next_stream++;
        int err     = uv_tcp_init(&loop, &s->tcp);
        if (err != 0) {
            delete s;
            io_fail(err);
        }
        streams[s->id] = s;
        return s;
    }

    UVStream* stream_of(int64_t id) {
        auto found = streams.find(id);
        if (found == streams.end()) {
            throw LoopIOError{EBADF};
        }
        return found->second;
    }

    void close_now(UVStream* s) {
        if (!s->closed) {
            s->closed = true;
            uv_close(s->handle(), close_stream);
        }
        streams.erase(s->id);
        for (int64_t client: s->accepted) {
            auto found = streams.find(client);
            if (found != streams.end()) {
                close_now(found->second);
            }
        }
        s->accepted.clear();
    }

    static void on_alloc(uv_handle_t* handle, size_t, uv_buf_t* buf) {
        UVLoop* self = reinterpret_cast<UVStream*>(handle)->loop;
        *buf         = uv_buf_init(self->read_buffer, sizeof(self->read_buffer));
    }

    static void on_read(uv_stream_t* stream, ssize_t nread, uv_buf_t const*) {
        UVStream* s = reinterpret_cast<UVStream*>(stream);
        if (nread > 0) {
            s->buffer.append(s->loop->read_buffer, std::size_t(nread));
            if (s->buffer.size() >= read_ahead) {
                uv_read_stop(stream);
                s->reading = false;
            }
        } else if (nread < 0) {
            if (nread == UV_EOF) {
                s->eof = true;
            } else {
                s->error = int(-nread);
            }
            uv_read_stop(stream);
            s->reading = false;
        } else {
            return;  // EAGAIN
        }
        s->loop->fire(s->read_watches);
        if (s->error != 0) {
            s->loop->fire(s->write_watches);
        }
    }

    void start_reading(UVStream* s) {
        if (!s->reading && !s->eof && s->error == 0 && !s->closed && s->buffer.size() < read_ahead) {
            int err = uv_read_start(s->stream(), on_alloc, on_read);
            if (err != 0) {
                s->error = -err;
            } else {
                s->reading = true;
            }
        }
    }

    static void on_connect(uv_connect_t* req, int status) {
        UVConnect* c = reinterpret_cast<UVConnect*>(req);
        UVStream*  s = c->stream;
        delete c;
        if (status == UV_ECANCELED || s->closed) {
            return;
        }
        if (status < 0) {
            s->error = -status;
        } else {
            s->connected = true;
            s->loop->start_reading(s);
        }
        s->loop->wake_all(s);
    }

    int64_t tcp_connect(std::string const& host, int port) override {
        sockaddr_storage addr;
        int              err = resolve(&loop, host, port, addr);
        if (err != 0) {
            io_fail(err);
        }
        UVStream*  s = new_stream();
        UVConnect* c = new UVConnect();
        c->stream    = s;
        err          = uv_tcp_connect(&c->req, &s->tcp, reinterpret_cast<sockaddr const*>(&addr), on_connect);
        if (err != 0) {
            delete c;
            close_now(s);
            io_fail(err);
        }
        return s->id;
    }

    static void on_connection(uv_stream_t* server, int status) {
        UVStream* s    = reinterpret_cast<UVStream*>(server);
        UVLoop*   self = s->loop;
        if (status < 0) {
            s->error = -status;
            self->fire(s->read_watches);
            return;
        }
        UVStream* client;
        try {
            client = self->new_stream();
        } catch (LoopIOError const& e) {
            s->error = e.code;
            self->fire(s->read_watches);
            return;
        }
        if (uv_accept(server, client->stream()) != 0) {
            self->close_now(client);
            return;
        }
        client->connected = true;
        self->start_reading(client);
        s->accepted.push_back(client->id);
        self->fire(s->read_watches);
    }

    int64_t tcp_listen(std::string const& host, int port, int backlog) override {
        sockaddr_storage addr;
        int              err = resolve(&loop, host, port, addr);
        if (err != 0) {
            io_fail(err);
        }
        UVStream* s = new_stream();
        s->server   = true;
        err         = uv_tcp_bind(&s->tcp, reinterpret_cast<sockaddr const*>(&addr), 0);
        if (err == 0) {
            err = uv_listen(s->stream(), backlog, on_connection);
        }
        if (err != 0) {
            close_now(s);
            io_fail(err);
        }
        return s->id;
    }

    int64_t tcp_accept(int64_t server) override {
        UVStream* s = stream_of(server);
        if (s->accepted.empty()) {
            if (s->error != 0) {
                throw LoopIOError{s->error};
            }
            return -1;
        }
        int64_t client = s->accepted.front();
        s->accepted.pop_front();
        return client;
    }

    bool io_read(int64_t handle, std::size_t max, std::string& out) override {
        UVStream* s = stream_of(handle);
        if (!s->buffer.empty()) {
            std::size_t n = std::min(max, s->buffer.size());
            out.assign(s->buffer, 0, n);
            s->buffer.erase(0, n);
            start_reading(s);
            return true;
        }
        if (s->eof) {
            out.clear();
            return true;
        }
        if (s->error != 0) {
            throw LoopIOError{s->error};
        }
        return false;
    }

    static void on_write(uv_write_t* req, int status) {
        UVWrite*  w = reinterpret_cast<UVWrite*>(req);
        UVStream* s = w->stream;
        s->write_pending -= w->data.size();
        delete w;
        if (status < 0 && status != UV_ECANCELED && s->error == 0) {
            s->error = -status;
        }
        if (s->write_pending == 0 || s->error != 0) {
            s->loop->fire(s->write_watches);
        }
        if (s->closing && s->write_pending == 0) {
            s->loop->close_now(s);
        }
    }

    void io_write(int64_t handle, std::string data) override {
        UVStream* s = stream_of(handle);
        if (s->error != 0) {
            throw LoopIOError{s->error};
        }
        if (s->closing) {
            throw LoopIOError{EPIPE};
        }
        if (data.empty()) {
            return;
        }
        UVWrite* w = new UVWrite();
        w->data    = std::move(data);
        w->stream  = s;
        uv_buf_t buf = uv_buf_init(&w->data[0], unsigned(w->data.size()));
        int      err = uv_write(&w->req, s->stream(), &buf, 1, on_write);
        if (err != 0) {
            delete w;
            io_fail(err);
        }
        s->write_pending += buf.len;
    }

    std::size_t io_write_pending(int64_t handle) override {
        auto found = streams.find(handle);
        return found == streams.end() ? 0 : found->second->write_pending;
    }

    static void on_shutdown(uv_shutdown_t* req, int) { delete req; }

    void io_shutdown(int64_t handle) override {
        UVStream* s = stream_of(handle);
        if (s->error != 0 || s->closing) {
            return;
        }
        uv_shutdown_t* req = new uv_shutdown_t();
        int            err = uv_shutdown(req, s->stream(), on_shutdown);
        if (err != 0) {
            delete req;
            if (err != UV_ENOTCONN) {
                io_fail(err);
            }
        }
    }

    void io_close(int64_t handle) override {
        auto found = streams.find(handle);
        if (found == streams.end()) {
            return;
        }
        UVStream* s = found->second;
        s->closing  = true;
        if (s->write_pending == 0 || s->error != 0) {
            close_now(s);
        } else {
            // closed by on_write once sent
            uv_read_stop(s->stream());
            s->reading = false;
        }
    }

    bool io_watch(int64_t handle, bool writing, int64_t id) override {
        auto found = streams.find(handle);
        if (found == streams.end()) {
            return false;  // closed: the caller sees it
        }
        UVStream* s = found->second;
        if (writing ? s->writable() : s->readable()) {
            return false;
        }
        (writing ? s->write_watches : s->read_watches).push_back(id);
        return true;
    }

    void io_unwatch(int64_t handle, int64_t id) override {
        auto found = streams.find(handle);
        if (found != streams.end()) {
            for (std::vector<int64_t>* watches: {&found->second->read_watches, &found->second->write_watches}) {
                watches->erase(std::remove(watches->begin(), watches->end(), id), watches->end());
            }
        }
    }

    int io_error(int64_t handle) override {
        auto found = streams.find(handle);
        return found == streams.end() ? 0 : found->second->error;
    }

    void io_address(int64_t handle, bool peer, std::string& host, int& port) override {
        UVStream*        s = stream_of(handle);
        sockaddr_storage addr;
        int              len = sizeof(addr);
        int              err = peer ? uv_tcp_getpeername(&s->tcp, reinterpret_cast<sockaddr*>(&addr), &len)
                                    : uv_tcp_getsockname(&s->tcp, reinterpret_cast<sockaddr*>(&addr), &len);
        if (err != 0) {
            io_fail(err);
        }
        char name[64] = {0};
        if (addr.ss_family == AF_INET6) {
            sockaddr_in6* a6 = reinterpret_cast<sockaddr_in6*>(&addr);
            uv_ip6_name(a6, name, sizeof(name));
            port = ntohs(a6->sin6_port);
        } else {
            sockaddr_in* a4 = reinterpret_cast<sockaddr_in*>(&addr);
            uv_ip4_name(a4, name, sizeof(name));
            port = ntohs(a4->sin_port);
        }
        host = name;
    }

    void wakeup() override {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        woken = true;
        uv_async_send(&wake);
    }
};

}  // namespace

std::unique_ptr<LoopBackend> make_libuv_loop() { return std::make_unique<UVLoop>(); }

#else

std::unique_ptr<LoopBackend> make_libuv_loop() { return nullptr; }

#endif

}  // namespace rvm
}  // namespace lython
