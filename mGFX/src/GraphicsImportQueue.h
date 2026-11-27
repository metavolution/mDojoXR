#pragma once

#include "mgfx/GraphicsImport.h"
#include "vk/RenderGraph.h"
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <variant>
#include <type_traits>
#include <vector>

namespace mgfx {

// Engine-local handoff ledger. Recording is an attempt; accepted submission is
// publication; observed completion permits release of the retained owner.
// Fixed slots and preallocated barrier arrays keep recording allocation-free.
class GraphicsImportQueue {
public:
    GraphicsImportQueue(std::uint32_t transfer, std::uint32_t graphics,
                        std::uint32_t capacity, VkDeviceSize byteBudget)
        : m_transfer(transfer), m_graphics(graphics), m_byteBudget(byteBudget) {
        if (capacity == 0 || capacity > 65536 || byteBudget == 0)
            throw std::invalid_argument("invalid graphics import capacity");
        m_entries.resize(capacity);
        m_images.reserve(capacity);
        m_buffers.reserve(capacity);
    }

    // Atomic admission: false means capacity pressure, with no retained inputs.
    // Invalid/duplicate resources are contract errors. Bytes conservatively
    // count whole image allocations and whole buffer payloads, even for ranges.
    bool enqueue(std::span<const GraphicsImageImport> images,
                 std::span<const GraphicsBufferImport> buffers) {
        std::lock_guard lock(m_mutex);
        std::size_t free = 0;
        for (const auto& e : m_entries) if (!e.resource) ++free;
        if (images.size() > free || buffers.size() > free - images.size()) return false;
        VkDeviceSize bytes = 0;
        auto account = [&](VkDeviceSize amount) {
            if (amount > m_byteBudget - m_bytes - bytes) return false;
            bytes += amount;
            return true;
        };
        for (std::size_t i = 0; i < images.size(); ++i) {
            const auto& r = images[i];
            if (!r.owner || r.owner->handle() == VK_NULL_HANDLE || !r.stages || !r.access ||
                r.range.aspectMask != VK_IMAGE_ASPECT_COLOR_BIT ||
                r.range.baseArrayLayer != 0 || r.range.layerCount != 1 ||
                r.range.levelCount == 0 || r.range.baseMipLevel >= r.owner->mipLevels() ||
                r.range.levelCount > r.owner->mipLevels() - r.range.baseMipLevel)
                throw std::invalid_argument("invalid graphics image import");
            for (const auto& e : m_entries)
                if (e.resource && std::holds_alternative<GraphicsImageImport>(*e.resource) &&
                    std::get<GraphicsImageImport>(*e.resource).owner->handle() == r.owner->handle())
                    throw std::invalid_argument("duplicate graphics image import");
            for (std::size_t j = 0; j < i; ++j)
                if (images[j].owner->handle() == r.owner->handle())
                    throw std::invalid_argument("duplicate graphics image import");
            if (!account(r.owner->allocationSize())) return false;
        }
        for (std::size_t i = 0; i < buffers.size(); ++i) {
            const auto& r = buffers[i];
            if (!r.owner || r.owner->handle() == VK_NULL_HANDLE || !r.stages || !r.access ||
                r.size == 0 || r.offset >= r.owner->size() || r.size > r.owner->size() - r.offset)
                throw std::invalid_argument("invalid graphics buffer import");
            for (const auto& e : m_entries)
                if (e.resource && std::holds_alternative<GraphicsBufferImport>(*e.resource) &&
                    std::get<GraphicsBufferImport>(*e.resource).owner->handle() == r.owner->handle())
                    throw std::invalid_argument("duplicate graphics buffer import");
            for (std::size_t j = 0; j < i; ++j)
                if (buffers[j].owner->handle() == r.owner->handle())
                    throw std::invalid_argument("duplicate graphics buffer import");
            if (!account(r.owner->size())) return false;
        }
        auto slot = m_entries.begin();
        auto store = [&](const auto& resource) {
            while (slot->resource) ++slot;
            slot->resource.emplace(resource);
            slot->state = State::Pending;
            ++slot;
        };
        for (const auto& r : images) store(r);
        for (const auto& r : buffers) store(r);
        m_bytes += bytes;
        m_pending += images.size() + buffers.size();
        return true;
    }

    void collectCompleted(std::uint64_t completedSerial) {
        std::lock_guard lock(m_mutex);
        if (m_submitted == 0) return;
        for (auto& e : m_entries) {
            if (e.resource && e.state == State::Submitted && e.serial <= completedSerial) {
                m_bytes -= std::visit([](const auto& r) -> VkDeviceSize {
                    if constexpr (std::is_same_v<std::decay_t<decltype(r)>, GraphicsImageImport>)
                        return r.owner->allocationSize();
                    else return r.owner->size();
                }, *e.resource);
                e.resource.reset();
                e.state = State::Empty;
                e.serial = 0;
                --m_submitted;
            }
        }
    }

    void registerAcquirePass(vk::RenderGraph& graph) {
        std::lock_guard lock(m_mutex);
        if (m_pending == 0) return;
        if (m_attemptActive)
            throw std::logic_error("graphics import attempt already staged");
        graph.addPass("GraphicsImportAcquire").execute([this](VkCommandBuffer cmd) { record(cmd); }).build();
        for (auto& e : m_entries)
            if (e.resource && e.state == State::Pending) e.state = State::Prepared;
        m_pending = 0;
        m_attemptActive = true;
    }

    // A zero serial after a native submit attempt leaves recorded use unknown.
    // Quarantine those owners without retrying or claiming a completion serial.
    // Prepared entries never executed, even if a fallback submission was accepted.
    void settle(std::uint64_t acceptedSerial, bool submissionAttempted = false) noexcept {
        std::lock_guard lock(m_mutex);
        if (!m_attemptActive) return;
        for (auto& e : m_entries) {
            if (!e.resource) continue;
            if (e.state == State::Recorded && acceptedSerial != 0) {
                e.state = State::Submitted;
                e.serial = acceptedSerial;
                ++m_submitted;
            } else if (e.state == State::Recorded && submissionAttempted) {
                e.state = State::Quarantined;
            } else if (e.state == State::Prepared || e.state == State::Recorded) {
                e.state = State::Pending;
                ++m_pending;
            }
        }
        m_attemptActive = false;
    }

private:
    enum class State { Empty, Pending, Prepared, Recorded, Submitted, Quarantined };
    struct Entry {
        std::optional<std::variant<GraphicsImageImport, GraphicsBufferImport>> resource;
        State state = State::Empty;
        std::uint64_t serial = 0;
    };

    void record(VkCommandBuffer cmd) {
        std::lock_guard lock(m_mutex);
        m_images.clear();
        m_buffers.clear();
        const bool separate = m_transfer != m_graphics;
        const auto srcStage = separate ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_COPY_BIT;
        const auto srcAccess = separate ? VK_ACCESS_2_NONE : VK_ACCESS_2_TRANSFER_WRITE_BIT;
        for (const auto& e : m_entries) {
            if (!e.resource || e.state != State::Prepared) continue;
            if (const auto* r = std::get_if<GraphicsImageImport>(&*e.resource)) {
                VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                b.srcStageMask = srcStage; b.srcAccessMask = srcAccess;
                b.dstStageMask = r->stages; b.dstAccessMask = r->access;
                b.srcQueueFamilyIndex = separate ? m_transfer : VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = separate ? m_graphics : VK_QUEUE_FAMILY_IGNORED;
                // Distinct families repeat the exact producer release layouts.
                // A shared family already completed the sampled-layout transition.
                b.oldLayout = separate ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                b.image = r->owner->handle(); b.subresourceRange = r->range;
                m_images.push_back(b);
            } else {
                const auto& bufferImport = std::get<GraphicsBufferImport>(*e.resource);
                VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
                b.srcStageMask = srcStage; b.srcAccessMask = srcAccess;
                b.dstStageMask = bufferImport.stages; b.dstAccessMask = bufferImport.access;
                b.srcQueueFamilyIndex = separate ? m_transfer : VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = separate ? m_graphics : VK_QUEUE_FAMILY_IGNORED;
                b.buffer = bufferImport.owner->handle(); b.offset = bufferImport.offset; b.size = bufferImport.size;
                m_buffers.push_back(b);
            }
        }
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(m_images.size());
        dependency.pImageMemoryBarriers = m_images.data();
        dependency.bufferMemoryBarrierCount = static_cast<std::uint32_t>(m_buffers.size());
        dependency.pBufferMemoryBarriers = m_buffers.data();
        vkCmdPipelineBarrier2(cmd, &dependency);
        for (auto& e : m_entries)
            if (e.resource && e.state == State::Prepared) e.state = State::Recorded;
    }

    std::uint32_t m_transfer, m_graphics;
    VkDeviceSize m_byteBudget, m_bytes = 0;
    std::size_t m_pending = 0, m_submitted = 0;
    bool m_attemptActive = false;
    std::mutex m_mutex;
    std::vector<Entry> m_entries;
    std::vector<VkImageMemoryBarrier2> m_images;
    std::vector<VkBufferMemoryBarrier2> m_buffers;
};

} // namespace mgfx
