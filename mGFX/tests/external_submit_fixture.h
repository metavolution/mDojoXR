// Shared host backing for tests executing the actual FrameLoop closure bodies.
#pragma once
#include "SculptureExternalSlotOwnership.h"
#include <mgfx/vk/FrameSubmissionBudget.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
using VkSemaphore = std::uint64_t;
using VkPipelineStageFlags2 = unsigned;
constexpr VkSemaphore VK_NULL_HANDLE = 0;
constexpr unsigned VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT = 1;
constexpr unsigned VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT = 2;
constexpr unsigned VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT = 4;
constexpr unsigned VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT = 8;

namespace mgfx::vk {
struct Buffer {};
class FrameLoop {
public:
#include "frame_contract.inc"
    // Adapter, storage, budget query and settlement bodies above are extracted
    // from production sources. This fixture owns no native device or queue.
    bool m_recording = true;
    FrameSubmissionBudget m_submissionBudget{};
    std::array<InlineSubmitCommitSlot, 2> m_inlineSubmitCommitSlots{};
    std::vector<SubmitCommit> m_submitCommits;
    std::vector<VkSemaphore> m_externalWaits, m_externalSignals;
    unsigned expectedWaitStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    FrameLoop() { m_submitCommits.reserve(m_inlineSubmitCommitSlots.size()); }
    ~FrameLoop() {
        settle(false);
        for (auto& slot : m_inlineSubmitCommitSlots) slot.resolve(false);
    }
    void occupyStorage() {
        for (auto& slot : m_inlineSubmitCommitSlots) {
            auto noop = [](bool) noexcept {};
            slot.emplace<decltype(noop)>(std::move(noop));
        }
    }
    bool enqueueExternalWait(VkSemaphore semaphore, unsigned stage) {
        require(semaphore == 11 && stage == expectedWaitStage, "ready wait identity");
        m_externalWaits.push_back(semaphore); return true;
    }
    bool enqueueExternalSignal(VkSemaphore semaphore, unsigned stage) {
        require(semaphore == 12 && stage == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, "release signal identity");
        m_externalSignals.push_back(semaphore); return true;
    }
};
} // namespace mgfx::vk
