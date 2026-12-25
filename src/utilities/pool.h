#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>

#if !BUILD_WEBASSEMBLY
#    include <future>
#    include <thread>
#endif

#include <type_traits>
#include <vector>

#include "utilities/stopwatch.h"

namespace lython {

#if BUILD_WEBASSEMBLY

class ThreadPool {};
#else

// Linux std::async does not like when you spawn too many threads at once
//
// The workers pop the tasks under `mux`; each has its own Stat_t (heap allocated: its address
// does not move when a worker is inserted), written by the worker and read by print (atomics)
class ThreadPool {
    public:
    using Task_t = std::function<void()>;
    using PopFun = std::function<std::optional<Task_t>()>;

    struct Stat_t;
    friend void worker_loop(ThreadPool* pool, Stat_t* stat);

    //! Instantiate a new thread pool
    //! use system default as the number of threads
    ThreadPool(std::size_t thread_count = std::thread::hardware_concurrency());

#    ifdef __linux__
    template <typename Fun, typename... Args>
    using Return_t = typename std::result_of<typename std::decay<Fun>::type(
        typename std::decay<Args>::type...)>::type;
#    else
    template <typename Fun, typename... Args>
    using Return_t = typename std::invoke_result<Fun, Args...>::type;
#    endif

    //! Queue a new Task
    template <typename Fun, typename... Args>
    std::future<Return_t<Fun, Args...>> queue_task(Fun&& fun, Args&&... args) {
        std::lock_guard lock(mux);

        if (threads.empty()) {
            throw std::runtime_error("ThreadPool: no worker to run the task");
        }

        // bind all the arguments to make the task easier to pass around
        auto task = std::bind(fun, args...);

        // promise need to outlive this scope and die when the task is over
        auto prom = std::make_shared<std::promise<Return_t<Fun, Args...>>>();

        tasks.emplace_back([prom, task]() {
            auto result = task();
            prom->set_value(result);
        });

        return prom->get_future();
    }

    //! Remove a task from the queue
    std::optional<Task_t> pop();

    //! Insert a new worker inside the thread pool
    void insert_worker();

    //! Shutdown the threadpool: the workers stop after their current task. With `wait` the
    //! workers are joined and removed, without it they are only told to stop (joined by the
    //! next shutdown(true) or the destructor)
    void shutdown(bool wait = false);

    //! Returns the number of threads
    std::size_t size() const;

    //! Print a usage report of the thread pool
    std::ostream& print(std::ostream& out) const;

    ~ThreadPool() { shutdown(true); }

    struct Stat_t {
        StopWatch<>::TimePoint start = StopWatch<>::Clock::now();  // when the worker was instantiated
        std::atomic<float>     work_time{0};      // time delta the worker was busy with a task
        std::atomic<int>       task{0};           // number of task the worker has completed
        std::atomic<int>       error{0};          // number of errors
        std::atomic<bool>      running{true};     // used to shutdown the worker
        std::atomic<bool>      sleeping{true};    // is the worker processing a task
    };

    private:
    // the vectors are changed under `mux` (by insert_worker, shutdown)
    mutable std::mutex                   mux;
    std::vector<std::thread>             threads;
    std::vector<std::unique_ptr<Stat_t>> stats;
    std::vector<Task_t>                  tasks;
};

#endif
}  // namespace lython
