#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace mgfx::core {

// A lightweight Task Graph / Thread Pool. Accepted work drains before workers
// are joined, including rollback if construction fails after starting a worker.
// Destruction and waitAll are host-owner operations; a worker must not wait for
// or destroy its own pool. Borrowed task inputs must survive their work, and
// returned future-owned resources may need a longer lifetime than the pool.
class TaskGraph {
public:
    explicit TaskGraph(std::size_t numThreads = std::thread::hardware_concurrency());
    ~TaskGraph() noexcept;

    TaskGraph(const TaskGraph&) = delete;
    TaskGraph& operator=(const TaskGraph&) = delete;

    // Submit a task and return a future for its result.
    template <typename F, typename... Args>
    auto enqueue(F&& f, Args&&... args) -> std::future<std::invoke_result_t<F, Args...>> {
        using ReturnType = std::invoke_result_t<F, Args...>;

        auto task = std::make_shared<std::packaged_task<ReturnType()>>(
            std::bind(std::forward<F>(f), std::forward<Args>(args)...)
        );

        std::future<ReturnType> res = task->get_future();
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            if (m_stop) {
                throw std::runtime_error("TaskGraph::enqueue called on stopped TaskGraph");
            }
            m_tasks.emplace([task]() { (*task)(); });
        }
        m_condition.notify_one();
        return res;
    }

    // Wait for the queue and active work to become empty, including release of
    // each executor-owned task wrapper. Concurrent producers can enqueue after
    // return; callers must quiesce them before releasing borrowed resources.
    // Future-owned results/callable state are not released by this operation.
    void waitAll();

private:
    void stopAndJoin() noexcept;

    std::vector<std::thread> m_workers;
    std::queue<std::function<void()>> m_tasks;

    std::mutex m_queueMutex;
    std::condition_variable m_condition;
    std::condition_variable m_waitCondition;

    std::atomic<bool> m_stop{false};
    std::atomic<std::size_t> m_activeTasks{0};
};

} // namespace mgfx::core
