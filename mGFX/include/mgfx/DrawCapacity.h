#pragma once

#include <cstdint>
#include <exception>

namespace mgfx {

// Storage policy, independent of instance bytes, culling entries and GPU cost.
inline constexpr std::uint32_t kDefaultDrawItemCapacity = 8192;

enum class DrawCapacityStage : std::uint8_t {
    SubmissionItems,
    InstanceBytes,
    PublicationItems,
    ClassificationItems,
    CullingIndices,
    TranslucentItems,
};

// Requested and available use the stage's unit: items, bytes or index slots.
// Operation names are static literals; failure reporting owns no heap string.
struct DrawCapacityFailure {
    DrawCapacityStage stage;
    std::uint64_t requested;
    std::uint64_t available;
    const char* operation;
};

class DrawCapacityError final : public std::exception {
public:
    explicit DrawCapacityError(DrawCapacityFailure failure) noexcept
        : m_failure(failure) {}

    [[nodiscard]] const DrawCapacityFailure& failure() const noexcept {
        return m_failure;
    }

    [[nodiscard]] const char* what() const noexcept override {
        switch (m_failure.stage) {
        case DrawCapacityStage::SubmissionItems:
            return "DrawQueue: whole-call draw item capacity exhausted";
        case DrawCapacityStage::InstanceBytes:
            return "DrawQueue: per-frame instance byte capacity exhausted";
        case DrawCapacityStage::PublicationItems:
            return "DrawQueue: publication buffer lacks prepared item capacity";
        case DrawCapacityStage::ClassificationItems:
            return "FrameDrawIndex: draw item capacity exhausted";
        case DrawCapacityStage::CullingIndices:
            return "FrameDrawIndex: requested culling indices exceed prepared storage";
        case DrawCapacityStage::TranslucentItems:
            return "MeshPass: translucent ordering capacity exhausted";
        }
        return "Draw capacity exhausted";
    }

private:
    DrawCapacityFailure m_failure;
};

inline void requireDrawCapacity(DrawCapacityStage stage,
                                std::uint64_t requested,
                                std::uint64_t available,
                                const char* operation) {
    if (requested > available) {
        throw DrawCapacityError({stage, requested, available, operation});
    }
}

} // namespace mgfx
