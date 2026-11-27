#pragma once

// Owner-thread publication queue connecting AsyncUploader releases to the next
// graphics frame's acquire phase. It is a synchronization owner, not an Engine
// policy owner: producers publish complete batches, FrameOrchestrator leases one
// coherent snapshot, and FrameLoop settles its submission outcome. Successful
// snapshots remain owned by their frame slot through GPU retirement.

#include <cstdint>
#include <exception>
#include <mutex>
#include <vector>

#include "mgfx/FrameRenderTypes.h"

namespace mgfx {

struct TransferAcquireCapacity {
    std::uint32_t images = 1024;
    std::uint32_t buffers = 8192;
};

class TransferAcquireCapacityError final : public std::exception {
public:
    enum class Kind { Images, Buffers };
    TransferAcquireCapacityError(Kind kind, std::size_t requested,
                                 std::size_t available) noexcept
        : m_kind(kind), m_requested(requested), m_available(available) {}
    const char* what() const noexcept override {
        return "Transfer acquire batch exceeds generation capacity";
    }
    Kind kind() const noexcept { return m_kind; }
    std::size_t requested() const noexcept { return m_requested; }
    std::size_t available() const noexcept { return m_available; }
private:
    Kind m_kind;
    std::size_t m_requested;
    std::size_t m_available;
};

class TransferAcquireQueue {
public:
    explicit TransferAcquireQueue(TransferAcquireCapacity capacity = {});
    TransferAcquireCapacity capacity() const noexcept { return m_capacity; }

    void publish(std::vector<ImageAcquire>&& images,
                 std::vector<BufferAcquire>&& buffers);

    // One recording lease at a time. Caller storage must be empty and prepared
    // to capacity. Counts remain charged until queue submission is resolved.
    // No allocation or resource destruction occurs in this handoff.
    [[nodiscard]] bool drain(std::vector<ImageAcquire>& images,
                             std::vector<BufferAcquire>& buffers);

    // FrameLoop's no-throw submit commit returns a rejected recording to the
    // queue, or accepts it while retaining owners in caller's frame-slot store
    // until its GPU fence retires. The leased vectors must not be mutated.
    void resolve(bool submitted, std::vector<ImageAcquire>& images,
                 std::vector<BufferAcquire>& buffers) noexcept;

private:
    const TransferAcquireCapacity m_capacity;
    std::mutex m_mutex;
    std::vector<ImageAcquire> m_images;
    std::vector<BufferAcquire> m_buffers;
    std::size_t m_leasedImages = 0;
    std::size_t m_leasedBuffers = 0;
    bool m_leaseActive = false;
};

} // namespace mgfx
