#include <catch2/catch_all.hpp>
#include <iostream>
#include <sstream>
#include <vector>

#include "utilities/pool.h"

using namespace lython;

TEST_CASE("pool") {
    SECTION("size") {
        ThreadPool pool(2);
        REQUIRE(pool.size() == 2);
    }

    SECTION("insert_worker") {
        ThreadPool pool(2);
        pool.insert_worker();
        REQUIRE(pool.size() == 2 + 1);
    }

    SECTION("schedule") {
        ThreadPool pool(2);

        auto future = pool.queue_task([](int a, int b) { return a + b; }, 1, 2);

        future.wait();

        REQUIRE(future.get() == 3);
    }

    SECTION("report") {
        ThreadPool pool(2);
        for (int i = 0; i < 8; i++) {
            pool.queue_task([]() {
                std::this_thread::sleep_for(std::chrono::microseconds(1));
                return true;
            });
        }

        std::this_thread::sleep_for(std::chrono::microseconds(5));
        pool.print(std::cout);
        pool.shutdown(true);
    }

    SECTION("shutdown") {
        ThreadPool pool(2);
        pool.shutdown(true);
        REQUIRE(pool.size() == 0);
    }

    SECTION("restart pool") {
        ThreadPool pool(2);
        pool.shutdown(true);
        REQUIRE(pool.size() == 0);
        pool.insert_worker();
        REQUIRE(pool.size() == 1);
        pool.shutdown(true);
        REQUIRE(pool.size() == 0);
    }

    // the workers are inserted while the others run tasks (their state used to live in a vector
    // that moved), the report is printed while they run (ThreadSanitizer: no data race)
    SECTION("insert_worker while running") {
        ThreadPool                    pool(1);
        std::vector<std::future<int>> results;
        for (int i = 0; i < 64; i++) {
            results.push_back(pool.queue_task([](int v) { return v * 2; }, i));
            if (i % 8 == 0) {
                pool.insert_worker();
            }
        }
        std::stringstream report;
        pool.print(report);
        int total = 0;
        for (auto& result: results) {
            total += result.get();
        }
        REQUIRE(total == 64 * 63);
        REQUIRE(pool.size() == 1 + 8);
    }

    SECTION("shutdown without wait") {
        ThreadPool pool(2);
        pool.shutdown(false);
        pool.shutdown(true);
        REQUIRE(pool.size() == 0);
    }
}
