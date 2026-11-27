#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "mgfx/TemporalObjectId.h"
#include "mgfx/math/Types.h"

namespace mgfx {

struct TemporalRigidPose final {
    TemporalObjectId object{};
    math::mat4 model{1.0f};
    // Renderer-owned deformation flags; the caller's object revision still
    // covers mesh, material, topology and packed vertex/instance overrides.
    std::uint32_t deformationSignature = 0U;
};

// Bounded accepted predecessor ledger.
//
// Only the immediately preceding accepted render is useful to TAA.  On an
// accepted submission the complete current candidate replaces the ledger;
// objects absent from that frame are deliberately forgotten.  A rejected
// submission leaves the prior accepted ledger untouched so a retry observes
// exactly the same predecessor.
class TemporalRigidHistory final {
public:
    explicit TemporalRigidHistory(std::size_t capacity = 4096U)
        : capacity_(capacity) {
        accepted_.reserve(capacity_);
    }

    void configureCapacity(std::size_t capacity) {
        // Keep the accepted predecessor and the old admission limit intact if
        // allocation fails; commit() relies on all admitted storage being reserved.
        accepted_.reserve(capacity);
        capacity_ = capacity;
        accepted_.clear();
        renderSequence_ = 0U;
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t size() const noexcept { return accepted_.size(); }
    [[nodiscard]] std::uint64_t renderSequence() const noexcept { return renderSequence_; }

    [[nodiscard]] bool findPredecessor(
            TemporalObjectId object,
            std::uint64_t expectedAcceptedSequence,
            math::mat4& outModel,
            std::uint32_t deformationSignature = 0U) const noexcept {
        if (!object.valid() || expectedAcceptedSequence == 0U ||
            renderSequence_ != expectedAcceptedSequence) {
            return false;
        }
        const auto it = std::lower_bound(
            accepted_.begin(), accepted_.end(), object,
            [](const TemporalRigidPose& pose, TemporalObjectId id) {
                return pose.object < id;
            });
        if (it == accepted_.end() || it->object != object ||
            it->deformationSignature != deformationSignature) return false;
        outModel = it->model;
        return true;
    }

    // Candidates must contain at most one pose per object.  The Engine checks
    // conflicting duplicate IDs before this boundary because that conflict is
    // a frame-admission fact.  Capacity failure is observation pressure, not a
    // native or mathematical fault.
    [[nodiscard]] bool commit(
            std::span<const TemporalRigidPose> candidates,
            std::uint64_t acceptedRenderSequence) noexcept {
        if (acceptedRenderSequence == 0U || candidates.size() > capacity_) {
            return false;
        }
        accepted_.assign(candidates.begin(), candidates.end());
        std::sort(accepted_.begin(), accepted_.end(),
            [](const TemporalRigidPose& a, const TemporalRigidPose& b) {
                return a.object < b.object;
            });
        renderSequence_ = acceptedRenderSequence;
        return true;
    }

    // Use when the frame was accepted but its rigid candidate could not be
    // represented coherently (for example capacity/conflicting IDs).  Advancing
    // the sequence while clearing entries prevents stale N-1 transforms from
    // masquerading as the predecessor of N+1.
    void invalidateAt(std::uint64_t acceptedRenderSequence) noexcept {
        accepted_.clear();
        renderSequence_ = acceptedRenderSequence;
    }

    void clear() noexcept {
        accepted_.clear();
        renderSequence_ = 0U;
    }

private:
    std::size_t capacity_ = 0U;
    std::vector<TemporalRigidPose> accepted_;
    std::uint64_t renderSequence_ = 0U;
};

} // namespace mgfx
