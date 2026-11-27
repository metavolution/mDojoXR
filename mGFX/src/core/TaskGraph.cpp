#include "mgfx/core/TaskGraph.h"

namespace mgfx::core {

TaskGraph::TaskGraph(std::size_t numThreads) {
    if (numThreads == 0) {
        numThreads = 1;
    }

    // Allocate vector storage before starting any thread. A later native
    // thread-creation failure still needs explicit joining: this constructor
    // would otherwise unwind through joinable std::thread members.
    m_workers.reserve(numThreads);
    try {
        for (std::size_t i = 0; i < numThreads; ++i) {
            m_workers.emplace_back([this] {
                for (;;) {
                    std::function<void()> task;

                    {
                        std::unique_lock<std::mutex> lock(this->m_queueMutex);
                        this->m_condition.wait(lock, [this] {
                            return this->m_stop || !this->m_tasks.empty();
                        });

                        if (this->m_stop && this->m_tasks.empty()) {
                            return;
                        }

                        task = std::move(this->m_tasks.front());
                        this->m_tasks.pop();
                        this->m_activeTasks++;
                    }

                    task();
                    // Release our callable ownership before advertising idle. A
                    // future may independently retain its result/shared state.
                    task = {};

                    {
                        std::unique_lock<std::mutex> lock(this->m_queueMutex);
                        this->m_activeTasks--;
                        if (this->m_tasks.empty() && this->m_activeTasks == 0) {
                            this->m_waitCondition.notify_all();
                        }
                    }
                }
            });
        }
    } catch (...) {
        stopAndJoin();
        throw;
    }
}

TaskGraph::~TaskGraph() noexcept {
    stopAndJoin();
}

void TaskGraph::stopAndJoin() noexcept {
    {
        std::unique_lock<std::mutex> lock(m_queueMutex);
        m_stop = true;
    }
    m_condition.notify_all();
    for (std::thread& worker : m_workers) {
        if (worker.joinable()) worker.join();
    }
}

void TaskGraph::waitAll() {
    std::unique_lock<std::mutex> lock(m_queueMutex);
    m_waitCondition.wait(lock, [this] {
        return m_tasks.empty() && m_activeTasks == 0;
    });
}

} // namespace mgfx::core
