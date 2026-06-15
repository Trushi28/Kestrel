#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <vector>

namespace kestrel {

// ── ThreadPool ────────────────────────────────────────────────────────────────
// Fixed-size pool.  submit() wraps any callable in a packaged_task and
// returns a future.  FIFO work queue protected by a single mutex + condvar.
//
// Phase 2 upgrade: replace the std::queue + mutex with a lock-free MPMC
// ring (e.g. Dmitry Vyukov's bounded MPMC queue) to eliminate contention
// under high connection counts.
class ThreadPool {
  public:
    explicit ThreadPool(size_t n = std::thread::hardware_concurrency());
    ~ThreadPool();

    // Non-copyable, non-movable
    ThreadPool(const ThreadPool&)            = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    template <typename F, typename... Args>
    auto submit(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<F, Args...>>;

    size_t size()       const noexcept { return _workers.size(); }
    size_t queuedJobs() const noexcept {
        std::lock_guard lk(_mu);
        return _tasks.size();
    }

  private:
    std::vector<std::thread>          _workers;
    std::queue<std::function<void()>> _tasks;
    mutable std::mutex                _mu;
    std::condition_variable           _cv;
    std::atomic<bool>                 _stop{false};

    void workerLoop();
};

// ── Template implementation (must be in header) ───────────────────────────────
template <typename F, typename... Args>
auto ThreadPool::submit(F&& f, Args&&... args)
    -> std::future<std::invoke_result_t<F, Args...>>
{
    using R   = std::invoke_result_t<F, Args...>;
    auto task = std::make_shared<std::packaged_task<R()>>(
        [f = std::forward<F>(f),
         ... a = std::forward<Args>(args)]() mutable { return f(std::move(a)...); }
    );
    auto fut = task->get_future();
    {
        std::lock_guard lk(_mu);
        if (_stop.load(std::memory_order_relaxed))
            throw std::runtime_error("ThreadPool is shutting down");
        _tasks.emplace([t = std::move(task)] { (*t)(); });
    }
    _cv.notify_one();
    return fut;
}

} // namespace kestrel
