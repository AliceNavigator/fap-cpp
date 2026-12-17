#pragma once

#include <algorithm>
#include <atomic>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace fap {

// Runs fn(0..count-1) on at most `workers` threads.  The first exception thrown
// by any task is rethrown on the calling thread after all workers finish.
inline void parallel_for(size_t count, int workers,
                         const std::function<void(size_t)>& fn) {
    if (count == 0) return;
    const size_t threads_wanted =
        std::min<size_t>(static_cast<size_t>(std::max(1, workers)), count);
    if (threads_wanted <= 1) {
        for (size_t i = 0; i < count; ++i) fn(i);
        return;
    }

    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    std::exception_ptr first_error;
    std::mutex error_mutex;

    auto body = [&]() {
        for (;;) {
            const size_t index = next.fetch_add(1);
            if (index >= count || failed.load()) break;
            try {
                fn(index);
            } catch (...) {
                std::lock_guard<std::mutex> lock(error_mutex);
                if (!first_error) first_error = std::current_exception();
                failed.store(true);
                break;
            }
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(threads_wanted);
    for (size_t i = 0; i < threads_wanted; ++i) pool.emplace_back(body);
    for (auto& thread : pool) thread.join();

    if (first_error) std::rethrow_exception(first_error);
}

}  // namespace fap
