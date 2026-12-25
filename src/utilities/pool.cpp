#include "pool.h"
#include "logging/logging.h"
#include <iostream>

namespace lython {

#if BUILD_WEBASSEMBLY
#else

void worker_loop(ThreadPool* pool, ThreadPool::Stat_t* stat);

ThreadPool::ThreadPool(std::size_t thread_count) {
    tasks.reserve(128);
    stats.reserve(thread_count);
    threads.reserve(thread_count);

    for (std::size_t i = 0; i < thread_count; ++i) {
        insert_worker();
    }
}

std::optional<ThreadPool::Task_t> ThreadPool::pop() {
    std::lock_guard       lock(mux);
    std::optional<Task_t> task;

    if (tasks.size() > 0) {
        task = *(tasks.end() - 1);
        tasks.pop_back();
    }

    return task;
}

void ThreadPool::insert_worker() {
    std::lock_guard lock(mux);
    stats.push_back(std::make_unique<Stat_t>());
    threads.emplace_back(worker_loop, this, stats.back().get());
}

void ThreadPool::shutdown(bool wait) {
    std::vector<std::thread> stopped;
    {
        std::lock_guard lock(mux);
        for (auto& state: stats) {
            state->running = false;
        }
        if (!wait) {
            return;
        }
        stopped.swap(threads);
    }

    // outside of the lock: a worker finishing its task pops under it
    for (auto& thread: stopped) {
        thread.join();
    }

    std::lock_guard lock(mux);
    stats.clear();
}

std::size_t ThreadPool::size() const {
    std::lock_guard lock(mux);
    return threads.size();
}

std::ostream& ThreadPool::print(std::ostream& out) const {
    std::lock_guard lock(mux);
    auto            end         = StopWatch<>::Clock::now();
    int             total_tasks = 0;

    out << fmt::format("| {:4} | {:6} | {:4} | {} |\n", "#id", "busy%", "task", "sleep");
    out << "|------+--------+------+-------|\n";

    for (std::size_t i = 0; i < stats.size(); ++i) {
        Stat_t const& stat  = *stats[i];
        auto          total = float(StopWatch<>::diff(stat.start, end));
        auto          busy  = stat.work_time.load() * 100 / total;
        int           ntask = stat.task.load();

        total_tasks += ntask;

        out << fmt::format("| {:4} | {:6.2f} | {:4} | {:5} |\n", i, busy, ntask, stat.sleeping.load());
    }

    out << fmt::format("    Total Tasks: {}\n", total_tasks);
    out << fmt::format("Remaining Tasks: {}\n", tasks.size());
    return out;
}

void worker_loop(ThreadPool* pool, ThreadPool::Stat_t* stat) {
    while (stat->running) {
        auto maybe_task = pool->pop();

        if (maybe_task.has_value()) {
            stat->sleeping = false;
            StopWatch<> chrono;

            std::function<void()> task = maybe_task.value();
            task();

            stat->work_time = stat->work_time.load() + float(chrono.stop());
            stat->task += 1;
            stat->sleeping = true;
        } else {
            std::this_thread::yield();
        }
    }
}

#endif
}  // namespace lython
