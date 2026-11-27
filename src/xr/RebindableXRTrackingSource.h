#pragma once

// Stable borrowed-XR adapter for hosts that may replace the owning XrSession.
//
// TrackingPipeline may safely keep a pointer to this object for the entire run.
// The native XR source behind it can be unbound while a presentation island is
// retired, then rebound to a fully constructed replacement before another
// canonical sample is admitted.  The monotonically changing continuity
// generation combines replacement and successful source-local origin changes,
// letting TrackingPipeline re-anchor kinematic history without
// pretending that LiveXR became a different persisted tracking source.

#include <cstdint>
#include <limits>

#include "xr/XRTrackingSource.h"

namespace mdojo {

class RebindableXRTrackingSource final : public XRTrackingSource {
public:
    RebindableXRTrackingSource() = default;
    explicit RebindableXRTrackingSource(XRTrackingSource& source) noexcept {
        bind(source);
    }

    void bind(XRTrackingSource& source) noexcept {
        if (m_source == &source) return;
        m_source = &source;
        m_sourceContinuityGeneration = source.continuityGeneration();
        advanceGeneration();
    }

    void unbind() noexcept { m_source = nullptr; }

    [[nodiscard]] bool bound() const noexcept { return m_source != nullptr; }

    [[nodiscard]] std::uint64_t continuityGeneration() const noexcept override {
        return m_continuityGeneration;
    }

    OpenXRSampleResult sample(XRSample& out) override {
        if (m_source == nullptr) {
            out = {};
            return {
                OpenXRSampleStatus::TemporarilyUnavailable,
                OpenXRFailureStage::None,
                0,
            };
        }
        const OpenXRSampleResult result = m_source->sample(out);
        if (result.sampled()) {
            const std::uint64_t generation = m_source->continuityGeneration();
            if (generation != m_sourceContinuityGeneration) {
                m_sourceContinuityGeneration = generation;
                advanceGeneration();
            }
        }
        return result;
    }

private:
    void advanceGeneration() noexcept {
        // Change rather than saturate: the consumer compares identities, not
        // counts. Addition/composition of two independent counters could alias.
        m_continuityGeneration =
            m_continuityGeneration == std::numeric_limits<std::uint64_t>::max()
                ? 1 : m_continuityGeneration + 1;
    }

    XRTrackingSource* m_source = nullptr;
    std::uint64_t m_sourceContinuityGeneration = 0;
    std::uint64_t m_continuityGeneration = 0;
};

}  // namespace mdojo
