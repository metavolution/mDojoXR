#pragma once

// Backend-private owner for the existing synchronous setup uploads. Callers
// declare it after staging resources so retirement runs before those resources
// unwind. Native queue access uses Device's alias-aware host ownership guard.
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"

#include <exception>

namespace mgfx::vk {

class ColdGraphicsCommands {
public:
    explicit ColdGraphicsCommands(Device& device)
        : m_owner(device), m_device(device.logical()), m_queue(device.graphicsQueue()) {
        try {
            VkCommandPoolCreateInfo poolInfo{};
            poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
            poolInfo.queueFamilyIndex = device.queueFamilies().graphics;
            VkCommandPool pool = VK_NULL_HANDLE;
            VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &pool));
            m_pool = pool;

            VkCommandBufferAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocation.commandPool = m_pool;
            allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocation.commandBufferCount = 1;
            VkCommandBuffer command = VK_NULL_HANDLE;
            VK_CHECK(vkAllocateCommandBuffers(m_device, &allocation, &command));
            m_command = command;

            VkCommandBufferBeginInfo begin{};
            begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            VK_CHECK(vkBeginCommandBuffer(m_command, &begin));
        } catch (...) {
            destroy();
            throw;
        }
    }

    ~ColdGraphicsCommands() noexcept {
        if (m_state == State::Pending) {
            (void)retire();
            requireRetired();
        }
        destroy();
    }

    ColdGraphicsCommands(const ColdGraphicsCommands&) = delete;
    ColdGraphicsCommands& operator=(const ColdGraphicsCommands&) = delete;

    [[nodiscard]] VkCommandBuffer commandBuffer() const noexcept { return m_command; }

    void submitAndWait() {
        if (m_state != State::Recording)
            throw std::logic_error("Cold graphics commands cannot be submitted twice");
        VK_CHECK(vkEndCommandBuffer(m_command));

        VkCommandBufferSubmitInfo commandInfo{};
        commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        commandInfo.commandBuffer = m_command;
        VkSubmitInfo2 submission{};
        submission.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submission.commandBufferInfoCount = 1;
        submission.pCommandBufferInfos = &commandInfo;
        VkResult submitted;
        {
            const auto queueAccess = m_owner.lockGraphicsQueue();
            submitted = vkQueueSubmit2(m_queue, 1, &submission, VK_NULL_HANDLE);
        }
        // Vulkan guarantees OOM leaves referenced resources unaffected. Device
        // loss settles in-use obligations. Conservatively drain any other
        // unexpected submit result before caller-owned resources can unwind.
        m_state = submitted == VK_ERROR_OUT_OF_HOST_MEMORY ||
                  submitted == VK_ERROR_OUT_OF_DEVICE_MEMORY ||
                  submitted == VK_ERROR_DEVICE_LOST ? State::Settled : State::Pending;
        VK_CHECK(submitted);

        const VkResult waited = retire();
        if (m_state == State::Pending) {
            // An error is not completion. One cleanup wait protects staging
            // and the borrowed destination before propagation. Follow the
            // Engine/AsyncUploader terminal policy if retirement stays unknown.
            const VkResult cleanup = retire();
            requireRetired();
            // A lost device must reach reconstruction-aware callers even if
            // the first wait reported a different error. Otherwise keep it.
            VK_CHECK(cleanup);
        }
        VK_CHECK(waited);
    }

private:
    enum class State { Recording, Pending, Settled };

    [[nodiscard]] VkResult retire() noexcept {
        const auto queueAccess = m_owner.lockGraphicsQueue();
        const VkResult result = vkQueueWaitIdle(m_queue);
        if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST)
            m_state = State::Settled;
        return result;
    }

    void requireRetired() const noexcept {
        if (m_state == State::Pending) std::terminate();
    }

    void destroy() noexcept {
        // Destroying the pool also frees its non-pending command buffer.
        if (m_pool != VK_NULL_HANDLE) vkDestroyCommandPool(m_device, m_pool, nullptr);
        m_pool = VK_NULL_HANDLE;
        m_command = VK_NULL_HANDLE;
    }

    Device& m_owner;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    VkCommandPool m_pool = VK_NULL_HANDLE;
    VkCommandBuffer m_command = VK_NULL_HANDLE;
    State m_state = State::Recording;
};

} // namespace mgfx::vk
