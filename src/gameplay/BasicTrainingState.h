#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gameplay/BasicTrainingPolicy.h"

namespace mdojo {

inline constexpr std::size_t kBasicTrainingMaxBlocks = 8;

struct BasicTrainingCounts {
    std::uint32_t targetHits = 0;
    std::uint32_t deflections = 0;
    std::uint32_t offHandBlocks = 0;
    std::uint32_t returnedDroneHits = 0;
    std::uint32_t playerHits = 0;
    std::uint32_t modeledCutKills = 0; // explicit game-model result, not physical cutting
};
struct BasicTrainingBlock {
    BasicTrainingPolicy policy{};
    // One-based Basic accepted step indices; frame indices belong to the
    // accepted tracking source and may restart across source discontinuities.
    std::uint32_t firstStep = 0, lastStep = 0;
    std::uint64_t firstFrame = 0, lastFrame = 0;
    double firstSourceSeconds = 0.0, lastSourceSeconds = 0.0;
    double activeRulesSeconds = 0.0;
    BasicTrainingCounts counts{};
};
struct BasicTrainingSummary {
    bool available = false;
    BasicResearchPolicy researchPolicy = BasicResearchPolicy::Disabled;
    std::uint32_t blockCount = 0;
    std::uint32_t rejectedRequests = 0;
    // Explicit pending policy survives run termination as an uncommitted
    // request, never an extra block that claims gameplay already happened.
    bool pending = false;
    BasicTrainingPolicy pendingPolicy{};
    BasicTrainingRequest lastRequest = BasicTrainingRequest::None;
    std::array<BasicTrainingBlock, kBasicTrainingMaxBlocks> blocks{};
};
struct BasicTrainingModel {
    bool available = false;
    BasicTrainingPolicy policy{};
    bool pending = false;
    BasicTrainingPolicy pendingPolicy{};
    BasicTrainingRequest lastRequest = BasicTrainingRequest::None;
    std::uint32_t blockIndex = 0;
    std::uint32_t rejectedRequests = 0;
    bool meleeAvailable = false, mixedAvailable = false;
    // Current executed block only; presentation must not infer this from total
    // drone destruction, which includes unrelated/legacy contact outcomes.
    std::uint32_t modeledCutKillsInBlock = 0;
};

// One Basic-owned, single-threaded transaction. Requesting cannot change the
// arena. The mode pre-admits the recipe, then commits BEFORE combat on a safe
// accepted step. Historical block capacity is never recycled or silently lost.
class BasicTrainingState {
public:
    explicit BasicTrainingState(BasicTrainingPolicy initial = {},
                                BasicResearchPolicy research = BasicResearchPolicy::Disabled) noexcept
        : m_policy(resolveBasicTrainingPolicy(initial, research)),
          m_researchPolicy(validBasicResearchPolicy(research) ? research : BasicResearchPolicy::Disabled) {
        m_summary.available = true;
        m_summary.researchPolicy = m_researchPolicy;
    }

    [[nodiscard]] BasicTrainingRequest request(const BasicTrainingPolicy& p) noexcept {
        BasicTrainingRequest result;
        if (!validBasicTrainingPolicy(p)) result = BasicTrainingRequest::InvalidPolicy;
        else if (!basicExerciseAvailable(p.exercise, m_researchPolicy)) result = BasicTrainingRequest::Unavailable;
        else if (m_summary.pending) result = BasicTrainingRequest::Busy;
        else if (sameBasicTrainingPolicy(p, m_policy)) result = BasicTrainingRequest::Unchanged;
        else if (m_summary.blockCount >= kBasicTrainingMaxBlocks) result = BasicTrainingRequest::HistoryFull;
        else {
            m_summary.pendingPolicy = p;
            m_summary.pending = true;
            result = BasicTrainingRequest::Queued;
        }
        m_summary.lastRequest = result;
        if (result != BasicTrainingRequest::Queued && result != BasicTrainingRequest::Unchanged) {
            add(m_summary.rejectedRequests, 1);
        }
        return result;
    }

    void beginStep(std::uint64_t frame, double sourceSeconds) noexcept {
        if (m_step != std::numeric_limits<std::uint32_t>::max()) ++m_step;
        m_frame = frame;
        m_sourceSeconds = sourceSeconds;
        if (m_summary.blockCount == 0) openBlock();
    }

    [[nodiscard]] bool canCommit() const noexcept {
        return m_summary.pending && m_summary.blockCount > 0 &&
               m_summary.blockCount < kBasicTrainingMaxBlocks;
    }
    // First-step replacement retains block 1; later commits append a block.
    [[nodiscard]] std::uint32_t pendingBlockIndex() const noexcept {
        return m_step == 1 && m_summary.blockCount == 1 ? 1 : m_summary.blockCount + 1;
    }
    [[nodiscard]] const BasicTrainingPolicy& pendingPolicy() const noexcept {
        return m_summary.pendingPolicy;
    }
    // Called only after canCommit() and recipe admission. Value publication is
    // bounded and cannot fail; the mode's pre-reserved arena rebuild follows.
    void commit() noexcept {
        if (!canCommit()) return;
        m_policy = m_summary.pendingPolicy;
        m_summary.pending = false;
        m_summary.lastRequest = BasicTrainingRequest::Committed;
        // A request already queued at construction can commit before the first
        // interaction. There is no executed old block to close in that case.
        if (m_step == 1 && m_summary.blockCount == 1) current().policy = m_policy;
        else openBlock();
    }
    void finishStep(float activeRulesSeconds) noexcept {
        if (m_summary.blockCount == 0) return;
        auto& block = current();
        block.lastStep = m_step;
        block.lastFrame = m_frame;
        block.lastSourceSeconds = m_sourceSeconds;
        if (std::isfinite(activeRulesSeconds) && activeRulesSeconds > 0.0f) {
            block.activeRulesSeconds += activeRulesSeconds;
        }
    }
    void observe(const BasicTrainingCounts& counts) noexcept {
        if (m_summary.blockCount == 0) return;
        auto& c = current().counts;
        add(c.targetHits, counts.targetHits); add(c.deflections, counts.deflections);
        add(c.offHandBlocks, counts.offHandBlocks);
        add(c.returnedDroneHits, counts.returnedDroneHits); add(c.playerHits, counts.playerHits);
        add(c.modeledCutKills, counts.modeledCutKills);
    }
    [[nodiscard]] const BasicTrainingPolicy& policy() const noexcept { return m_policy; }
    [[nodiscard]] BasicResearchPolicy researchPolicy() const noexcept { return m_researchPolicy; }
    [[nodiscard]] BasicTrainingModel model() const noexcept {
        return {true, m_policy, m_summary.pending, m_summary.pendingPolicy,
                m_summary.lastRequest, m_summary.blockCount, m_summary.rejectedRequests,
                basicExerciseAvailable(BasicExercise::Melee, m_researchPolicy),
                basicExerciseAvailable(BasicExercise::Mixed, m_researchPolicy),
                m_summary.blockCount > 0
                    ? m_summary.blocks[m_summary.blockCount - 1].counts.modeledCutKills
                    : 0u};
    }
    [[nodiscard]] const BasicTrainingSummary& summary() const noexcept { return m_summary; }

private:
    static void add(std::uint32_t& value, std::uint32_t amount) noexcept {
        value += amount < std::numeric_limits<std::uint32_t>::max() - value
            ? amount : std::numeric_limits<std::uint32_t>::max() - value;
    }
    BasicTrainingBlock& current() noexcept { return m_summary.blocks[m_summary.blockCount - 1]; }
    void openBlock() noexcept {
        auto& block = m_summary.blocks[m_summary.blockCount++];
        block.policy = m_policy;
        block.firstStep = block.lastStep = m_step;
        block.firstFrame = block.lastFrame = m_frame;
        block.firstSourceSeconds = block.lastSourceSeconds = m_sourceSeconds;
    }
    BasicTrainingPolicy m_policy{};
    BasicResearchPolicy m_researchPolicy = BasicResearchPolicy::Disabled;
    BasicTrainingSummary m_summary{};
    std::uint32_t m_step = 0;
    std::uint64_t m_frame = 0;
    double m_sourceSeconds = 0.0;
};
static_assert(sizeof(BasicTrainingSummary) <= 1024,
              "Completed-step snapshots must keep the exercise ledger compact");
} // namespace mdojo
