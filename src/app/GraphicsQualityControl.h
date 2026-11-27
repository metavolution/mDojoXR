#pragma once

// Small app-owned control plane for live graphics-quality requests.
//
// Presentation runtimes own the expensive Engine + DojoScene transaction.
// This value-only controller owns only operator intent and provenance:
//
//   requestLatest() -> one pending latest-wins intent
//   service()       -> one synchronous presentation transaction
//   snapshot()      -> requested/effective/counter facts for review
//
// It deliberately has no Vulkan, window, OpenXR, settings-UI, or threading
// ownership. Multiple UI/input events may arrive before the next safe frame
// boundary; only the latest request is serviced, while superseded intent is
// counted explicitly instead of spawning redundant GPU generations.

#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include "app/GraphicsQualityPolicy.h"
#include "app/GraphicsQualityTransition.h"

namespace mdojo {

struct GraphicsQualityControlSnapshot {
    ResolvedGraphicsQuality requested = resolveGraphicsQuality(
        GraphicsProfile::Mobile, GraphicsDetail::High);
    ResolvedGraphicsQuality effective = requested;

    // Monotonic app-level intent/generation facts. These survive presentation
    // device reconstruction and therefore describe the run more usefully than
    // a renderer object's local generation counter.
    std::uint64_t requestSerial = 0;
    std::uint64_t effectiveGeneration = 1;

    std::uint32_t appliedTransitions = 0;
    std::uint32_t rejectedRequests = 0;
    std::uint32_t supersededRequests = 0;
    bool pending = false;
};

[[nodiscard]] inline GraphicsQualityControlSnapshot
makeGraphicsQualityControlSnapshot(ResolvedGraphicsQuality initial) {
    GraphicsQualityControlSnapshot snapshot;
    snapshot.requested = initial;
    snapshot.effective = initial;
    return snapshot;
}

class GraphicsQualityControl {
public:
    explicit GraphicsQualityControl(ResolvedGraphicsQuality initial)
        : m_snapshot(makeGraphicsQualityControlSnapshot(initial)) {}

    [[nodiscard]] const GraphicsQualityControlSnapshot& snapshot() const noexcept {
        return m_snapshot;
    }

    [[nodiscard]] bool hasPending() const noexcept {
        return m_snapshot.pending;
    }

    [[nodiscard]] const ResolvedGraphicsQuality& requested() const noexcept {
        return m_snapshot.requested;
    }

    [[nodiscard]] const ResolvedGraphicsQuality& effective() const noexcept {
        return m_snapshot.effective;
    }

    // Latest-wins request admission. Re-requesting the already-pending value is
    // a no-op. Requesting the currently effective value cancels an older
    // pending change without constructing a redundant renderer generation.
    [[nodiscard]] bool requestLatest(ResolvedGraphicsQuality requested) noexcept {
        if (hasPending() && sameGraphicsSelection(m_snapshot.requested, requested)) return false;
        if (!hasPending() &&
            sameGraphicsSelection(m_snapshot.requested, requested) &&
            sameGraphicsSelection(m_snapshot.effective, requested)) {
            return false;
        }

        increment(m_snapshot.requestSerial);
        if (hasPending()) increment(m_snapshot.supersededRequests);
        m_snapshot.requested = requested;
        m_snapshot.pending = !sameGraphicsSelection(m_snapshot.effective, requested);
        return true;
    }

    // Service exactly one latest request at a caller-selected safe boundary.
    // The transition function is intentionally injected so desktop and Quest
    // retain their native lifetime knowledge. A rejected transaction leaves
    // the runtime-reported effective selection authoritative.
    template <typename TransitionFn>
    [[nodiscard]] std::optional<GraphicsQualityTransitionReceipt> service(
        TransitionFn&& transition) {
        if (!hasPending()) return std::nullopt;

        // Consume a value copy before calling the native transaction. A new
        // request made during service remains queued for the next boundary;
        // an exception cannot silently retry this expensive generation change.
        const ResolvedGraphicsQuality requested = m_snapshot.requested;
        const auto servicedSerial = m_snapshot.requestSerial;
        m_snapshot.pending = false;

        GraphicsQualityTransitionReceipt receipt =
            std::forward<TransitionFn>(transition)(requested);
        m_snapshot.effective = receipt.effective;
        // Reentrant intent was compared with the old effective generation.
        // Reconcile it against the backend's accepted result before returning:
        // returning to the old selection may now require another transaction,
        // while a newly requested selection may already have been adopted.
        if (m_snapshot.requestSerial != servicedSerial)
            m_snapshot.pending = !sameGraphicsSelection(m_snapshot.effective, m_snapshot.requested);

        switch (receipt.status) {
            case GraphicsQualityTransitionStatus::Applied:
                increment(m_snapshot.appliedTransitions);
                increment(m_snapshot.effectiveGeneration);
                break;
            case GraphicsQualityTransitionStatus::Rejected:
                increment(m_snapshot.rejectedRequests);
                break;
            case GraphicsQualityTransitionStatus::Unchanged:
                break;
        }
        return receipt;
    }

private:
    template <typename T>
    static void increment(T& value) noexcept {
        if (value != std::numeric_limits<T>::max()) ++value;
    }

    // requested + pending are the queue itself and its review provenance;
    // keeping a second pending payload would duplicate the same authority.
    GraphicsQualityControlSnapshot m_snapshot;
};

}  // namespace mdojo
