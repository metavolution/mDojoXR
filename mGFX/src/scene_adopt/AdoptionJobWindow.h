#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <future>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mgfx/core/TaskGraph.h"
#include "TexturePreparationWindow.h"

namespace mgfx::scene_adopt {

// Owner-thread only: workers never access this fixed-capacity FIFO ring.
// The owner must quiesce submitted work before destroying borrowed resources.
class AdoptionJobWindow {
public:
    AdoptionJobWindow(std::uint32_t maxJobs, std::size_t decodedLimit,
                      std::size_t workspaceLimit)
        : m_jobs(checkedCapacity(maxJobs)), m_preparation(decodedLimit, workspaceLimit) {}

    AdoptionJobWindow(const AdoptionJobWindow&) = delete;
    AdoptionJobWindow& operator=(const AdoptionJobWindow&) = delete;
    AdoptionJobWindow(AdoptionJobWindow&&) = delete;
    AdoptionJobWindow& operator=(AdoptionJobWindow&&) = delete;
    ~AdoptionJobWindow() = default;

    void waitForRoom(std::size_t decoded = 0, std::size_t workspace = 0) {
        if (m_failure) std::rethrow_exception(m_failure);
        m_preparation.validate(decoded, workspace);
        while (m_count == m_jobs.size() || !m_preparation.canFit(decoded, workspace)) {
            retireOldest();
            if (m_failure) std::rethrow_exception(m_failure);
        }
    }

    template<class F>
    void enqueue(core::TaskGraph& taskGraph, F&& task,
                 std::size_t decoded = 0, std::size_t workspace = 0) {
        waitForRoom(decoded, workspace);
        auto future = taskGraph.enqueue(std::forward<F>(task));

        // Every operation after submission is non-throwing; the future and its
        // reservation always enter the preallocated ring together.
        const std::size_t remaining = m_jobs.size() - m_head;
        const std::size_t tail = m_count < remaining ? m_head + m_count : m_count - remaining;
        auto& job = m_jobs[tail];
        job.future = std::move(future);
        job.decoded = decoded;
        job.workspace = workspace;
        m_preparation.reserve(decoded, workspace);
        ++m_count;
    }

    void drain() noexcept {
        while (m_count != 0)
            retireOldest();
    }

    std::exception_ptr failure() const noexcept { return m_failure; }

private:
    struct Job {
        std::future<void> future;
        std::size_t decoded = 0;
        std::size_t workspace = 0;
    };

    static std::size_t checkedCapacity(std::uint32_t maxJobs) {
        if (maxJobs == 0)
            throw std::invalid_argument("Engine::adopt: invalid adoption job limit");
        return maxJobs;
    }

    void retireOldest() noexcept {
        auto& job = m_jobs[m_head];
        try {
            job.future.get();
        } catch (...) {
            // FIFO retirement retains the first submitted worker failure for
            // the next admission check or transaction drain.
            if (!m_failure)
                m_failure = std::current_exception();
        }
        // Future readiness ends the job body, not GPU work or executor-wrapper
        // destruction; those have their own transaction lifetime guard.
        m_preparation.release(job.decoded, job.workspace);
        m_head = (m_head + 1 == m_jobs.size()) ? 0 : m_head + 1;
        --m_count;
    }

    std::vector<Job> m_jobs;
    TexturePreparationWindow m_preparation;
    std::size_t m_head = 0, m_count = 0;
    std::exception_ptr m_failure;
};

} // namespace mgfx::scene_adopt
