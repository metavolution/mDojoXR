#pragma once

#include "RayShadowGeometry.h"
#include <cstdint>
#include <span>
#include <exception>
#include <vector>

namespace mgfx::vk { class Context; }

namespace nature_ray_lab {
struct ReceiverGrid {
    Position origin{};
    float spacing = 0;
    Position towardLight{}; // normalized direction from receiver toward light
    float maxDistance = 0;
    std::uint32_t width = 0, height = 0;
};
// A fatal result means this device session must not submit more work. A
// standalone caller must contain/terminate the process if a submission could
// still reference lab resources; no ordinary resource retirement is implied.
enum class FatalRayFailure { DeviceLost, SubmissionUnsettled };
class FatalRayError final : public std::exception {
public:
    FatalRayError(FatalRayFailure failure, std::int32_t nativeResult) noexcept
        : failure_(failure), nativeResult_(nativeResult) {}
    [[nodiscard]] const char* what() const noexcept override {
        return failure_ == FatalRayFailure::DeviceLost ? "ray lab device lost" :
            "ray lab native submission/completion is unproven";
    }
    [[nodiscard]] FatalRayFailure failure() const noexcept { return failure_; }
    [[nodiscard]] std::int32_t nativeResult() const noexcept { return nativeResult_; }
private:
    FatalRayFailure failure_;
    std::int32_t nativeResult_;
};

struct ShadowResult {
    std::vector<std::uint32_t> visibility;
    std::uint32_t checkedSamples = 0, matchingSamples = 0;
    std::uint32_t litSamples = 0, shadowSamples = 0, ambiguousSamples = 0;
};

// Synchronous, one-shot laboratory. The caller must request and verify actual
// ray-query enablement before invoking; it receives only completed readback.
// FatalRayError reports a lost device or submission with unproven completion;
// unproven submitted handles are retained and the caller must stop the session.
// This laboratory does not supply live-device reconstruction. The 512 MiB
// limit counts all eight actual VkDeviceMemory allocation requirements, not
// driver-internal pipeline/AS metadata or other Context allocations.
[[nodiscard]] ShadowResult trace(mgfx::vk::Context& context,
    std::span<const Position> positions, std::span<const std::uint32_t> indices,
    GeometryFacts facts, ReceiverGrid grid);
} // namespace nature_ray_lab
