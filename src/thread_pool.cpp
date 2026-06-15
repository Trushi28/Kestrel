#include "kestrel/thread_pool.hpp"

namespace kestrel {

ThreadPool::ThreadPool(size_t n) {
    if (n == 0) n = std::thread::hardware_concurrency();
    if (n == 0) n = 4;
    _workers.reserve(n);
    for (size_t i = 0; i < n; ++i)
        _workers.emplace_back([this] { workerLoop(); });
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard lk(_mu);
        _stop.store(true, std::memory_order_release);
    }
    _cv.notify_all();
    for (auto& t : _workers) t.join();
}

void ThreadPool::workerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock lk(_mu);
            _cv.wait(lk, [this] {
                return _stop.load(std::memory_order_relaxed) || !_tasks.empty();
            });
            if (_stop.load(std::memory_order_relaxed) && _tasks.empty()) return;
            task = std::move(_tasks.front());
            _tasks.pop();
        }
        task();
    }
}

} // namespace kestrel
