#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mdojo {

// v5: the existing resolved melee-core ticket may own one *post-contact*
// modeled shell-traversal follow-up. This never changes the attack resolution.
inline constexpr const char* kAttackExposurePolicyName = "block-exposure-v5";
inline constexpr std::uint8_t kAttackAuthoredLanes = 8;
inline constexpr std::uint8_t kAttackUnassignedLane = kAttackAuthoredLanes;
inline constexpr std::size_t kAttackExposureBuckets = 2 * (kAttackAuthoredLanes + 1);
enum class AttackKind : std::uint8_t { Ranged, Melee };
enum class AttackPhase : std::uint8_t { None, Charging, Launched, Finished };
enum class AttackEnd : std::uint8_t { None, Resolved, Cancelled };
// Physical outcomes, not technique grades. Other remains explicit for direct hosts.
enum class AttackResolution : std::uint8_t {
    Other, Blade, Guard, Player, Miss,
    Intercept,         // legacy sphere-proxy interception (ungraded)
    InterceptCore,     // exact research, witnessed physical saber core
    InterceptAssisted, // exact research, only assisted-radius contact
};
inline constexpr std::size_t kAttackResolutionKinds = 8;
// Source-conditioned model outcomes: never physical severance or a movement
// quality grade. Every follow-up begins at one finished core-intercept ticket;
// terminal/interrupt counts are refinements, NOT new attack resolutions.
enum class AttackCutFollowupOutcome : std::uint8_t {
    Interrupted, ContinuityLost, ExpiredUngraded, CapacityExceeded,
    SameSideWithdrawal, SeparationUnresolved, ModeledUnderresolved,
    ModeledInconsistent, QualifiedNoArcade, QualifiedNotAdmitted,
    ArcadeModeledCommitted
};
inline constexpr std::size_t kAttackCutFollowupOutcomes = 11;
struct AttackCutFollowupTicket {
    std::uint64_t attackId = 0, actorLifetime = 0;
    std::uint32_t blockIndex = 0;
    bool open = false;
};
struct AttackCutFollowupCounts {
    std::uint32_t started = 0, pending = 0;
    std::array<std::uint32_t, kAttackCutFollowupOutcomes> outcomes{};
};
inline constexpr std::size_t kAttackExposureMaxBlocks = 8;
struct AttackBearing {
    float degrees = 0.0f;
    std::uint8_t lane = kAttackUnassignedLane;
    bool valid = false;
};

struct AttackTicket {
    std::uint64_t id = 0;
    std::uint64_t actorLifetime = 0;
    AttackKind kind = AttackKind::Ranged;
    std::uint8_t authoredLane = kAttackUnassignedLane;
    AttackPhase phase = AttackPhase::None;
    AttackEnd end = AttackEnd::None;
    std::uint32_t blockIndex = 0, continuity = 0;
    AttackBearing warningBearing{}, commitBearing{};
    AttackResolution resolution = AttackResolution::Other;
};
struct AttackExposureCounts {
    std::uint32_t admitted = 0, launched = 0, resolved = 0;
    std::uint32_t cancelledBeforeLaunch = 0, cancelledAfterLaunch = 0;
    std::uint32_t charging = 0, hostile = 0;
};
struct AttackExposureBlock {
    std::uint64_t firstAttackId = 0, lastAttackId = 0;
    std::uint32_t firstContinuity = 0, lastContinuity = 0, segmentCount = 0;
    std::array<AttackExposureCounts, 2> kinds{};
    std::array<std::uint32_t, kAttackAuthoredLanes + 1> warningBearings{}, commitBearings{};
    // The aggregate remains a convenient whole-block projection. The two
    // kind-specific histograms are authoritative refinements of the SAME
    // finished tickets; validAttackExposure requires exact reconciliation.
    // Index 0: ranged; index 1: melee. No second event owner/journal.
    std::array<std::uint32_t, kAttackResolutionKinds> resolutions{};
    std::array<std::array<std::uint32_t, kAttackResolutionKinds>, 2> resolutionsByKind{};
    AttackCutFollowupCounts cutFollowups{}; // at most one per resolved shell-core attack
};
struct AttackExposureSummary {
    bool available = false;
    std::uint64_t lastActorLifetime = 0, lastAttackId = 0;
    std::uint32_t rejectedAdmissions = 0;
    std::array<AttackExposureCounts, kAttackExposureBuckets> buckets{};
    std::uint32_t blockCount = 0, lastContinuity = 0;
    std::array<AttackExposureBlock, kAttackExposureMaxBlocks> blocks{};
};

[[nodiscard]] inline bool validAttackExposureCounts(const AttackExposureCounts& b) noexcept {
    return std::uint64_t(b.admitted) == std::uint64_t(b.charging) + b.launched + b.cancelledBeforeLaunch &&
        std::uint64_t(b.launched) == std::uint64_t(b.hostile) + b.resolved + b.cancelledAfterLaunch;
}
// Shared field projection avoids layout assumptions about this plain struct.
[[nodiscard]] inline std::array<std::uint32_t, 7> attackCountValues(const AttackExposureCounts& b) noexcept {
    return {b.admitted, b.launched, b.resolved, b.cancelledBeforeLaunch,
            b.cancelledAfterLaunch, b.charging, b.hostile};
}
[[nodiscard]] inline bool validAttackExposure(const AttackExposureSummary& s) noexcept {
    if (s.blockCount > kAttackExposureMaxBlocks) return false;
    std::uint64_t admitted = 0;
    std::array<std::array<std::uint64_t, 7>, 2> lifetime{}, attributed{};
    for (std::size_t i = 0; i < s.buckets.size(); ++i) {
        const auto& b = s.buckets[i];
        if (!validAttackExposureCounts(b)) return false;
        admitted += b.admitted;
        const auto values = attackCountValues(b);
        for (std::size_t j = 0; j < values.size(); ++j) lifetime[i / 9][j] += values[j];
    }
    std::uint64_t previousAttack = 0;
    std::uint32_t previousContinuity = 0;
    for (std::size_t i = 0; i < s.blockCount; ++i) {
        const auto& block = s.blocks[i];
        std::uint64_t count = 0, launched = 0, resolved = 0, warnings = 0, commits = 0, outcomes = 0;
        for (std::size_t kind = 0; kind < 2; ++kind) {
            const auto& b = block.kinds[kind];
            if (!validAttackExposureCounts(b) ||
                (i + 1 < s.blockCount && (b.charging || b.hostile))) return false;
            count += b.admitted; launched += b.launched; resolved += b.resolved;
            const auto values = attackCountValues(b);
            for (std::size_t j = 0; j < values.size(); ++j) attributed[kind][j] += values[j];
        }
        for (auto n : block.warningBearings) warnings += n;
        for (auto n : block.commitBearings) commits += n;
        for (auto n : block.resolutions) outcomes += n;
        // Resolve every ticket once, with its originating kind, before any
        // whole-block projection. A matrix cannot borrow an outcome from the
        // other kind even when the aggregate total happens to remain valid.
        std::array<std::uint64_t, kAttackResolutionKinds> merged{};
        for (std::size_t kind = 0; kind < 2; ++kind) {
            std::uint64_t kindResolved = 0;
            for (std::size_t resolution = 0; resolution < kAttackResolutionKinds; ++resolution) {
                const auto value = block.resolutionsByKind[kind][resolution];
                kindResolved += value;
                merged[resolution] += value;
            }
            if (kindResolved != block.kinds[kind].resolved) return false;
        }
        for (std::size_t resolution = 0; resolution < kAttackResolutionKinds; ++resolution)
            if (merged[resolution] != block.resolutions[resolution]) return false;
        // A follow-up is a delayed interpretation of a PREVIOUSLY resolved
        // melee core intercept. It cannot mint an additional attack or attach
        // to a bolt, assisted-only contact, or another exercise block.
        const auto& follow = block.cutFollowups;
        std::uint64_t terminal = 0;
        for (const auto n : follow.outcomes) terminal += n;
        if (terminal + follow.pending != follow.started ||
            follow.started > block.resolutionsByKind[static_cast<std::size_t>(AttackKind::Melee)]
                                                  [static_cast<std::size_t>(AttackResolution::InterceptCore)])
            return false;
        // Exact-solid core/assisted are melee-only; no rifle bolt can acquire
        // this classification. A shell/core stop is not a clean-cut grade.
        if (block.resolutionsByKind[static_cast<std::size_t>(AttackKind::Ranged)]
                                   [static_cast<std::size_t>(AttackResolution::InterceptCore)] ||
            block.resolutionsByKind[static_cast<std::size_t>(AttackKind::Ranged)]
                                   [static_cast<std::size_t>(AttackResolution::InterceptAssisted)] ||
            count > std::numeric_limits<std::uint32_t>::max() ||
            warnings != count || commits != launched || outcomes != resolved) return false;
        if (count == 0) {
            if (block.firstAttackId || block.lastAttackId || block.firstContinuity ||
                block.lastContinuity || block.segmentCount) return false;
        } else {
            if (block.firstAttackId <= previousAttack || block.lastAttackId < block.firstAttackId ||
                block.lastAttackId > s.lastAttackId ||
                block.lastAttackId - block.firstAttackId + 1 != count ||
                block.firstContinuity <= previousContinuity ||
                block.lastContinuity < block.firstContinuity || block.lastContinuity > s.lastContinuity ||
                block.segmentCount == 0 ||
                block.segmentCount > count ||
                block.segmentCount != std::uint64_t(block.lastContinuity) - block.firstContinuity + 1) return false;
            previousAttack = block.lastAttackId;
            previousContinuity = block.lastContinuity;
        }
    }
    for (std::size_t kind = 0; kind < 2; ++kind)
        for (std::size_t j = 0; j < 7; ++j)
            if (attributed[kind][j] > lifetime[kind][j]) return false;
    return admitted == s.lastAttackId && s.lastContinuity <= s.lastAttackId &&
        (s.lastAttackId == 0 || (s.lastActorLifetime != 0 && s.lastContinuity != 0)) &&
        (s.available || (s.lastActorLifetime == 0 && s.lastAttackId == 0 && s.rejectedAdmissions == 0 &&
                         s.blockCount == 0 && s.lastContinuity == 0));
}

// Basic must attribute every lifecycle count to one of its retained blocks.
// Other hosts may deliberately leave attacks unassigned.
[[nodiscard]] inline bool completeAttackBlockAttribution(const AttackExposureSummary& s) noexcept {
    std::array<std::array<std::uint64_t, 7>, 2> lifetime{}, attributed{};
    for (std::size_t i = 0; i < s.buckets.size(); ++i) {
        const auto values = attackCountValues(s.buckets[i]);
        for (std::size_t j = 0; j < values.size(); ++j) lifetime[i / 9][j] += values[j];
    }
    if (s.blockCount > s.blocks.size()) return false;
    for (std::size_t i = 0; i < s.blockCount; ++i)
        for (std::size_t kind = 0; kind < 2; ++kind) {
            const auto values = attackCountValues(s.blocks[i].kinds[kind]);
            for (std::size_t j = 0; j < values.size(); ++j) attributed[kind][j] += values[j];
        }
    return attributed == lifetime;
}

// Tickets have one mutable owner (actor while revving/lunging, bolt after fire).
// Counters and identity sequences survive transient roster reconstruction.
class AttackExposureState {
public:
    AttackExposureState() noexcept { m_summary.available = true; }
    [[nodiscard]] std::uint64_t newActorLifetime() noexcept {
        if (m_summary.lastActorLifetime == std::numeric_limits<std::uint64_t>::max()) {
            reject(); return 0;
        }
        return ++m_summary.lastActorLifetime;
    }
    [[nodiscard]] bool canBindBlock(std::uint32_t index) const noexcept {
        return index > 0 && index <= kAttackExposureMaxBlocks &&
            (index == m_blockIndex || index == m_summary.blockCount + 1);
    }
    [[nodiscard]] bool bindBlock(std::uint32_t index) noexcept {
        if (!canBindBlock(index)) return false;
        if (index == m_blockIndex) return true;
        if (m_blockIndex != 0) {
            for (const auto& b : m_summary.blocks[m_blockIndex - 1].kinds)
                if (b.charging || b.hostile) return false;
        }
        closeContinuity();
        m_blockIndex = index;
        m_summary.blockCount = index;
        return true;
    }
    // Serial describes attack continuity, not a per-frame tracking-source journal.
    // Repeated empty quiescence cannot create fictitious segments.
    void closeContinuity() noexcept { m_segmentOpen = false; }
    [[nodiscard]] bool canBegin(AttackKind kind, std::uint8_t lane, std::uint64_t actor) noexcept {
        if (static_cast<unsigned>(kind) > 1 || lane > kAttackUnassignedLane || actor == 0 ||
            actor > m_summary.lastActorLifetime ||
            (!m_segmentOpen && m_summary.lastContinuity == std::numeric_limits<std::uint32_t>::max()) ||
            (m_blockIndex && blockAdmissions() >= std::numeric_limits<std::uint32_t>::max()) ||
            m_summary.lastAttackId == std::numeric_limits<std::uint64_t>::max() ||
            bucket(kind, lane).admitted == std::numeric_limits<std::uint32_t>::max()) {
            reject(); return false;
        }
        return true;
    }
    // Arena calls only after canBegin and capacity/scheduler admission, without
    // an intervening owner mutation. No failure or allocation at publication.
    [[nodiscard]] AttackTicket begin(AttackKind kind, std::uint8_t lane, std::uint64_t actor, AttackBearing bearing = {}) noexcept {
        auto& b = bucket(kind, lane);
        ++b.admitted; ++b.charging;
        if (!m_segmentOpen) { ++m_summary.lastContinuity; m_segmentOpen = true; }
        AttackTicket t{++m_summary.lastAttackId, actor, kind, lane, AttackPhase::Charging, AttackEnd::None};
        t.blockIndex = m_blockIndex; t.continuity = m_summary.lastContinuity;
        t.warningBearing = bearing;
        if (auto* block = ticketBlock(t)) {
            auto& c = block->kinds[static_cast<std::size_t>(kind)];
            ++c.admitted; ++c.charging;
            ++block->warningBearings[bearing.valid && bearing.lane < 8 ? bearing.lane : 8];
            if (block->firstAttackId == 0) {
                block->firstAttackId = t.id; block->firstContinuity = t.continuity;
            }
            if (block->lastContinuity != t.continuity) ++block->segmentCount;
            block->lastAttackId = t.id; block->lastContinuity = t.continuity;
        }
        return t;
    }
    void launch(AttackTicket& t, AttackBearing bearing = {}) noexcept {
        if (t.phase != AttackPhase::Charging || t.id == 0) return;
        auto& b = bucket(t.kind, t.authoredLane);
        --b.charging; ++b.hostile; ++b.launched;
        if (auto* block = ticketBlock(t)) {
            auto& c = block->kinds[static_cast<std::size_t>(t.kind)];
            --c.charging; ++c.hostile; ++c.launched;
            ++block->commitBearings[bearing.valid && bearing.lane < 8 ? bearing.lane : 8];
        }
        t.commitBearing = bearing;
        t.phase = AttackPhase::Launched;
    }
    void finish(AttackTicket& t, AttackEnd end, AttackResolution resolution = AttackResolution::Other) noexcept {
        if (t.id == 0 || (t.phase != AttackPhase::Charging && t.phase != AttackPhase::Launched) ||
            end == AttackEnd::None || (end == AttackEnd::Resolved && t.phase != AttackPhase::Launched)) return;
        auto& b = bucket(t.kind, t.authoredLane);
        if (t.phase == AttackPhase::Charging) { --b.charging; ++b.cancelledBeforeLaunch; }
        else {
            --b.hostile;
            if (end == AttackEnd::Resolved) ++b.resolved;
            else ++b.cancelledAfterLaunch;
        }
        if (auto* block = ticketBlock(t)) {
            auto& c = block->kinds[static_cast<std::size_t>(t.kind)];
            if (t.phase == AttackPhase::Charging) { --c.charging; ++c.cancelledBeforeLaunch; }
            else {
                --c.hostile;
                if (end == AttackEnd::Resolved) {
                    ++c.resolved;
                    const auto index = static_cast<std::size_t>(resolution);
                    const auto category = index < kAttackResolutionKinds ? index : 0;
                    ++block->resolutions[category];
                    ++block->resolutionsByKind[static_cast<std::size_t>(t.kind)][category];
                } else ++c.cancelledAfterLaunch;
            }
        }
        t.phase = AttackPhase::Finished;
        t.end = end;
        t.resolution = resolution;
    }
    // Begin only AFTER the core-intercept ticket has finished. The token stays
    // with its actor until a terminal source observation or a lifecycle stop;
    // blockIndex is frozen so a later exercise cannot steal its outcome.
    [[nodiscard]] AttackCutFollowupTicket beginCutFollowup(const AttackTicket& attack) noexcept {
        if (attack.id == 0 || attack.actorLifetime == 0 ||
            attack.kind != AttackKind::Melee ||
            attack.phase != AttackPhase::Finished ||
            attack.end != AttackEnd::Resolved ||
            attack.resolution != AttackResolution::InterceptCore) return {};
        AttackCutFollowupTicket token{attack.id, attack.actorLifetime, attack.blockIndex, true};
        if (attack.blockIndex == 0) return token; // other hosts: no Basic block
        if (attack.blockIndex > m_summary.blockCount) return {};
        auto& block = m_summary.blocks[attack.blockIndex - 1];
        auto& counts = block.cutFollowups;
        if (attack.id < block.firstAttackId || attack.id > block.lastAttackId ||
            counts.started == std::numeric_limits<std::uint32_t>::max() ||
            counts.pending == std::numeric_limits<std::uint32_t>::max() ||
            counts.started >= block.resolutionsByKind[1]
                [static_cast<std::size_t>(AttackResolution::InterceptCore)]) return {};
        ++counts.started;
        ++counts.pending;
        return token;
    }
    // One-shot finish: the actor supplies the very token returned by begin.
    // A second finish or an out-of-block outcome is a no-op. We cannot turn
    // the modeled result into a second ticket resolution or a legacy kill.
    void finishCutFollowup(AttackCutFollowupTicket& token,
                           AttackCutFollowupOutcome outcome) noexcept {
        if (!token.open) return;
        const auto index = static_cast<std::size_t>(outcome);
        if (index >= kAttackCutFollowupOutcomes) return;
        if (token.blockIndex != 0 && token.blockIndex <= m_summary.blockCount) {
            auto& block = m_summary.blocks[token.blockIndex - 1];
            auto& counts = block.cutFollowups;
            if (token.attackId >= block.firstAttackId &&
                token.attackId <= block.lastAttackId && counts.pending &&
                counts.outcomes[index] != std::numeric_limits<std::uint32_t>::max()) {
                --counts.pending;
                ++counts.outcomes[index];
            }
        }
        token.open = false;
    }
    [[nodiscard]] const AttackExposureSummary& summary() const noexcept { return m_summary; }

private:
    [[nodiscard]] std::uint64_t blockAdmissions() const noexcept {
        const auto& block = m_summary.blocks[m_blockIndex - 1];
        return std::uint64_t(block.kinds[0].admitted) + block.kinds[1].admitted;
    }
    AttackExposureBlock* ticketBlock(const AttackTicket& t) noexcept {
        return t.blockIndex ? &m_summary.blocks[t.blockIndex - 1] : nullptr;
    }
    AttackExposureCounts& bucket(AttackKind kind, std::uint8_t lane) noexcept {
        return m_summary.buckets[static_cast<std::size_t>(kind) * (kAttackAuthoredLanes + 1) + lane];
    }
    void reject() noexcept {
        if (m_summary.rejectedAdmissions != std::numeric_limits<std::uint32_t>::max()) ++m_summary.rejectedAdmissions;
    }
    AttackExposureSummary m_summary{};
    std::uint32_t m_blockIndex = 0;
    bool m_segmentOpen = false;
};
// The eight blocks add a fixed 52-byte shell-core follow-up tally each:
// started/pending plus eleven terminal categories, 416 bytes total over v4.
// No per-step allocation, retained per-contact sample log, or new outcome owner.
static_assert(sizeof(AttackExposureSummary) <= 3072, "Keep retained exposure compact");
} // namespace mdojo
