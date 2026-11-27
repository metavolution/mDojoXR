#include "mgfx/TransferAcquireQueue.h"

#include <cassert>
#include <iterator>
#include <stdexcept>
#include <type_traits>

#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Image.h"

namespace mgfx {

TransferAcquireQueue::TransferAcquireQueue(TransferAcquireCapacity capacity)
    : m_capacity(capacity) {
    m_images.reserve(capacity.images);
    m_buffers.reserve(capacity.buffers);
}

void TransferAcquireQueue::publish(std::vector<ImageAcquire>&& images,
                                   std::vector<BufferAcquire>&& buffers) {
    static_assert(std::is_nothrow_move_constructible_v<ImageAcquire>);
    static_assert(std::is_nothrow_move_constructible_v<BufferAcquire>);
    if (images.empty() && buffers.empty()) return;

    for (const auto& acquire : images) {
        if (!acquire.image || acquire.image->handle() == VK_NULL_HANDLE ||
            acquire.dstStageMask == VK_PIPELINE_STAGE_2_NONE ||
            acquire.dstAccessMask == VK_ACCESS_2_NONE) {
            throw std::invalid_argument(
                "TransferAcquireQueue::publish requires live images and consumer scopes");
        }
    }
    for (const auto& acquire : buffers) {
        if (!acquire.buffer || acquire.buffer->handle() == VK_NULL_HANDLE ||
            acquire.size == 0 || acquire.offset > acquire.buffer->size() ||
            acquire.size > acquire.buffer->size() - acquire.offset ||
            acquire.dstStageMask == VK_PIPELINE_STAGE_2_NONE ||
            acquire.dstAccessMask == VK_ACCESS_2_NONE) {
            throw std::invalid_argument(
                "TransferAcquireQueue::publish requires live buffer ranges and consumer scopes");
        }
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    // Charge queued AND recording work: a failed recording must always fit
    // back in the queue even if another producer publishes in the meantime.
    const auto imageCount = m_images.size() + m_leasedImages;
    const auto bufferCount = m_buffers.size() + m_leasedBuffers;
    if (images.size() > m_capacity.images - imageCount) {
        throw TransferAcquireCapacityError(TransferAcquireCapacityError::Kind::Images,
                                          images.size(), m_capacity.images - imageCount);
    }
    if (buffers.size() > m_capacity.buffers - bufferCount) {
        throw TransferAcquireCapacityError(TransferAcquireCapacityError::Kind::Buffers,
                                          buffers.size(), m_capacity.buffers - bufferCount);
    }

    // All storage is construction-owned; both demand checks precede moves.
    m_images.insert(m_images.end(),
                    std::make_move_iterator(images.begin()),
                    std::make_move_iterator(images.end()));
    m_buffers.insert(m_buffers.end(),
                     std::make_move_iterator(buffers.begin()),
                     std::make_move_iterator(buffers.end()));
}

bool TransferAcquireQueue::drain(std::vector<ImageAcquire>& images,
                                std::vector<BufferAcquire>& buffers) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_leaseActive || !images.empty() || !buffers.empty() ||
        images.capacity() < m_capacity.images ||
        buffers.capacity() < m_capacity.buffers) {
        throw std::logic_error("Transfer acquire drain requires idle prepared storage");
    }
    if (m_images.empty() && m_buffers.empty()) return false;
    images.swap(m_images);
    buffers.swap(m_buffers);
    m_leasedImages = images.size();
    m_leasedBuffers = buffers.size();
    m_leaseActive = true;
    return true;
}

void TransferAcquireQueue::resolve(bool submitted,
                                   std::vector<ImageAcquire>& images,
                                   std::vector<BufferAcquire>& buffers) noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    assert(m_leaseActive && images.size() == m_leasedImages &&
           buffers.size() == m_leasedBuffers);
    if (!submitted) {
        // Capacity includes the lease, and these record moves cannot throw.
        m_images.insert(m_images.end(), std::make_move_iterator(images.begin()),
                        std::make_move_iterator(images.end()));
        m_buffers.insert(m_buffers.end(), std::make_move_iterator(buffers.begin()),
                         std::make_move_iterator(buffers.end()));
        images.clear();
        buffers.clear();
    }
    m_leasedImages = m_leasedBuffers = 0;
    m_leaseActive = false;
}

} // namespace mgfx
